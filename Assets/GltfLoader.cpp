#include "Assets/GltfLoader.h"
#include "Assets/GltfLoadBudget.h"
#include "Core/PathText.h"
#include "Animation/AnimSampler.h"
#include "Core/Log.h"
#include "Math/MathDefines.h"
#include "Math/MathHelper.h"
#include "Math/Matrix3f.h"
#include "Math/Quaternion.h"
#include "Math/Vector3f.h"
#include "Math/Vector4f.h"

#include "cgltf/cgltf.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <cstring>
#include <cmath>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Dark
{
    namespace
    {
        Math::Matrix4f fromGltfMatrix(const float m[16])
        {
            // cgltf is column-major / column-vector. Engine is row-major / row-vector;
            // the 16 floats match as a memcpy (transpose of convention).
            Math::Matrix4f out;
            std::memcpy(out.m_afEntry, m, sizeof(float) * 16);
            return out;
        }

        constexpr cgltf_size kMaxAnimKeys = 4096;
        // Face libraries (ARKit and viseme sets) fit. Extra targets are dropped, curves repacked to match.
        constexpr cgltf_size kMaxMorphTargets = 256;
        constexpr cgltf_size kMaxMorphTargetsInFile = 4096;

        // File is strictly under root, part by part. A trailing separator on root is ignored.
        bool pathBelowRoot(const std::filesystem::path& file, const std::filesystem::path& root)
        {
            if (root.empty())
                return false;
            auto f = file.begin();
            for (auto r = root.begin(); r != root.end(); ++r)
            {
                if (r->empty())
                    continue;
                if (f == file.end() || *f != *r)
                    return false;
                ++f;
            }
            for (; f != file.end(); ++f)
            {
                if (!f->empty())
                    return true;
            }
            return false;
        }

        std::filesystem::path resolvedPath(const std::filesystem::path& path)
        {
            std::error_code       ec;
            std::filesystem::path out = std::filesystem::weakly_canonical(path, ec);
            if (ec)
                out = path.lexically_normal();
            if (std::filesystem::exists(path, ec) && !ec)
            {
                const std::filesystem::path real = std::filesystem::canonical(path, ec);
                if (!ec)
                    out = real;
            }
            return out;
        }

        // External glTF URIs stay under the document folder. Absolute, drive, ':' and ".." are
        // refused.
        bool confinedUnderGltfFolder(const std::filesystem::path& path, const std::filesystem::path& gltfFolder, bool allowFolderItself, std::filesystem::path* out = nullptr)
        {
            if (path.empty() || gltfFolder.empty())
                return false;
            const std::filesystem::path file = resolvedPath(path);
            const std::filesystem::path root = resolvedPath(gltfFolder);
            if (allowFolderItself && file == root)
            {
                if (out)
                    *out = file;
                return true;
            }
            if (!pathBelowRoot(file, root))
                return false;
            if (out)
                *out = file;
            return true;
        }

        bool confinedGltfRelativeUri(const char* decodedUri, const std::filesystem::path& gltfPath, std::filesystem::path& out)
        {
            out.clear();
            if (!decodedUri || decodedUri[0] == '\0')
                return false;
            const std::string_view text(decodedUri);
            if (text.find("://") != std::string_view::npos)
                return false;
            const std::filesystem::path relative = pathFromText(decodedUri);
            if (relative.empty() || relative.is_absolute() || relative.has_root_name() || relative.has_root_directory())
                return false;
            for (const std::filesystem::path& part : relative)
            {
                if (part == "..")
                    return false;
                for (const auto c : part.native())
                {
                    if (c == ':')
                        return false;
                }
            }
            return confinedUnderGltfFolder(gltfPath.parent_path() / relative, gltfPath.parent_path(), false, &out);
        }

        // cgltf joins buffer URIs onto the document path, then reads. Refuse a target that leaves
        // the document folder (including the document itself, which parse_file also reads this way).
        cgltf_result confinedGltfFileRead(const cgltf_memory_options* memory, const cgltf_file_options* file, const char* path, cgltf_size* size, void** data)
        {
            const char* folder = file && file->user_data ? static_cast<const char*>(file->user_data) : nullptr;
            if (!path || !folder || folder[0] == '\0')
                return cgltf_result_file_not_found;
            // cgltf joins the UTF-8 document folder with UTF-8 URIs, so the text is UTF-8.
            const std::filesystem::path filePath = pathFromText(path);
            if (!confinedUnderGltfFolder(filePath, pathFromText(folder), true, nullptr))
                return cgltf_result_file_not_found;

            void* (*allocFn)(void*, cgltf_size) = (memory && memory->alloc_func) ? memory->alloc_func : nullptr;
            void (*freeFn)(void*, void*)        = (memory && memory->free_func) ? memory->free_func : nullptr;
            void* allocUser                     = memory ? memory->user_data : nullptr;

#if defined(_WIN32)
            std::FILE* fp = nullptr;
            if (_wfopen_s(&fp, filePath.c_str(), L"rb") != 0)
                fp = nullptr;
#else
            std::FILE* fp = std::fopen(filePath.c_str(), "rb");
#endif
            if (!fp)
                return cgltf_result_file_not_found;

            // Honor *size like cgltf_default_file_read: a non-zero size is the declared
            // byteLength, so a short file is io_error and a long file is not fully loaded.
            cgltf_size fileSize = size ? *size : 0;
            if (fileSize == 0)
            {
                if (std::fseek(fp, 0, SEEK_END) != 0)
                {
                    std::fclose(fp);
                    return cgltf_result_io_error;
                }
#ifdef _MSC_VER
                const __int64 length = _ftelli64(fp);
#else
                const long length = std::ftell(fp);
#endif
                if (length < 0)
                {
                    std::fclose(fp);
                    return cgltf_result_io_error;
                }
                if (std::fseek(fp, 0, SEEK_SET) != 0)
                {
                    std::fclose(fp);
                    return cgltf_result_io_error;
                }
                fileSize = static_cast<cgltf_size>(length);
            }

            if (static_cast<uint64_t>(fileSize) > kMaxGltfFileBytes)
            {
                std::fclose(fp);
                return cgltf_result_io_error;
            }

            void* bytes = allocFn ? allocFn(allocUser, fileSize) : std::malloc(fileSize);
            if (!bytes)
            {
                std::fclose(fp);
                return cgltf_result_out_of_memory;
            }
            const cgltf_size got = std::fread(bytes, 1, fileSize, fp);
            std::fclose(fp);
            if (got != fileSize)
            {
                if (freeFn)
                    freeFn(allocUser, bytes);
                else
                    std::free(bytes);
                return cgltf_result_io_error;
            }
            if (size)
                *size = fileSize;
            if (data)
                *data = bytes;
            return cgltf_result_success;

        }

        const cgltf_accessor* findAttr(const cgltf_primitive& prim, cgltf_attribute_type type, int index = 0)
        {
            for (cgltf_size i = 0; i < prim.attributes_count; ++i)
            {
                if (prim.attributes[i].type == type && prim.attributes[i].index == index)
                    return prim.attributes[i].data;
            }
            return nullptr;
        }

        const cgltf_accessor* findTargetAttr(const cgltf_morph_target& target, cgltf_attribute_type type)
        {
            for (cgltf_size i = 0; i < target.attributes_count; ++i)
            {
                if (target.attributes[i].type == type && target.attributes[i].index == 0)
                    return target.attributes[i].data;
            }
            return nullptr;
        }

        bool accessorCountAllowed(const cgltf_accessor* acc)
        {
            return acc && acc->count > 0 && acc->count <= kMaxGltfAccessorCount;
        }

        bool chargeMesh(GltfLoadBudget& budget, uint64_t count, uint64_t bytesPerElement)
        {
            return budget.charge(count, bytesPerElement, GltfBudgetKind::MeshData, kMaxGltfMeshDataBytes);
        }

        bool chargeMorph(GltfLoadBudget& budget, uint64_t vertexCount)
        {
            return budget.charge(vertexCount, sizeof(Math::Vector3f), GltfBudgetKind::MorphDelta, kMaxGltfMorphDeltaBytes);
        }

        bool chargeAnim(GltfLoadBudget& budget, uint64_t count)
        {
            return budget.charge(count, sizeof(float), GltfBudgetKind::Animation, kMaxGltfAnimationBytes);
        }

        bool animationValuesMatch(const cgltf_accessor* acc, uint64_t expected)
        {
            if (!acc)
                return false;
            const uint64_t components = static_cast<uint64_t>(cgltf_num_components(acc->type));
            if (components == 0 || static_cast<uint64_t>(acc->count) > UINT64_MAX / components)
                return false;
            return components * static_cast<uint64_t>(acc->count) == expected;
        }

        void logChannelValues(AnimInterp interp)
        {
            if (interp == AnimInterp::CubicSpline)
                DE_LOG_ERROR("GltfLoader: CUBICSPLINE output count mismatch — skipping channel");
            else
                DE_LOG_WARN("GltfLoader: skipped channel with bad values");
        }

        bool unpackVec3(const cgltf_accessor* acc, std::vector<Math::Vector3f>& out)
        {
            if (!accessorCountAllowed(acc))
                return false;
            std::vector<float> tmp(static_cast<size_t>(acc->count) * 3u);
            if (cgltf_accessor_unpack_floats(acc, tmp.data(), tmp.size()) != tmp.size())
                return false;
            out.resize(acc->count);
            for (cgltf_size i = 0; i < acc->count; ++i)
                out[i] = Math::Vector3f(tmp[i * 3], tmp[i * 3 + 1], tmp[i * 3 + 2]);
            return true;
        }

        bool unpackVec2(const cgltf_accessor* acc, std::vector<Math::Vector2f>& out)
        {
            if (!accessorCountAllowed(acc))
                return false;
            std::vector<float> tmp(static_cast<size_t>(acc->count) * 2u);
            if (cgltf_accessor_unpack_floats(acc, tmp.data(), tmp.size()) != tmp.size())
                return false;
            out.resize(acc->count);
            for (cgltf_size i = 0; i < acc->count; ++i)
                out[i] = Math::Vector2f(tmp[i * 2], tmp[i * 2 + 1]);
            return true;
        }

        bool unpackVec4(const cgltf_accessor* acc, std::vector<Math::Vector4f>& out)
        {
            if (!accessorCountAllowed(acc) || acc->type != cgltf_type_vec4)
                return false;
            std::vector<float> tmp(static_cast<size_t>(acc->count) * 4u);
            if (cgltf_accessor_unpack_floats(acc, tmp.data(), tmp.size()) != tmp.size())
                return false;
            out.resize(acc->count);
            for (cgltf_size i = 0; i < acc->count; ++i)
                out[i] = Math::Vector4f(tmp[i * 4], tmp[i * 4 + 1], tmp[i * 4 + 2], tmp[i * 4 + 3]);
            return true;
        }

        bool unpackIndices(const cgltf_accessor* acc, uint32_t vertexCount, std::vector<uint32_t>& out)
        {
            if (!acc)
            {
                out.resize(vertexCount);
                for (uint32_t i = 0; i < vertexCount; ++i)
                    out[i] = i;
                return vertexCount >= 3;
            }
            if (!accessorCountAllowed(acc))
                return false;
            out.resize(acc->count);
            if (cgltf_accessor_unpack_indices(acc, out.data(), sizeof(uint32_t), out.size()) != out.size())
            {
                for (cgltf_size i = 0; i < acc->count; ++i)
                    out[i] = static_cast<uint32_t>(cgltf_accessor_read_index(acc, i));
            }
            for (uint32_t i : out)
            {
                if (i >= vertexCount)
                    return false;
            }
            return out.size() >= 3;
        }

        bool loadImageBytes(const cgltf_image* image, const std::filesystem::path& gltfPath, const cgltf_data* data, std::vector<GltfImageBytes>& decodedImages, GltfImageBlob& blob)
        {
            if (!image)
                return true;
            const cgltf_size imageSlot = cgltf_image_index(data, image);
            if (imageSlot < decodedImages.size() && decodedImages[imageSlot])
            {
                blob.bytes = decodedImages[imageSlot];
                return true;
            }
            auto keep = [&](std::vector<uint8_t> bytes) {
                auto shared = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
                if (imageSlot < decodedImages.size())
                    decodedImages[imageSlot] = shared;
                blob.bytes = std::move(shared);
            };
            if (image->uri)
            {
                std::string uri = image->uri;
                if (uri.rfind("data:", 0) == 0)
                {
                    const auto commaPos = uri.find(',');
                    if (commaPos == std::string::npos || commaPos < 7 || uri.compare(commaPos - 7, 7, ";base64") != 0)
                        return false;
                    const char* b64 = uri.c_str() + commaPos + 1;
                    size_t      n   = std::strlen(b64);
                    while (n > 0 && b64[n - 1] == '=')
                        --n;
                    const cgltf_size outLen = (n * 3) / 4;
                    cgltf_options    opt{};
                    void*            decoded = nullptr;
                    if (outLen == 0 || cgltf_load_buffer_base64(&opt, outLen, b64, &decoded) != cgltf_result_success || !decoded)
                        return false;
                    std::vector<uint8_t> bytes(static_cast<uint8_t*>(decoded), static_cast<uint8_t*>(decoded) + outLen);
                    std::free(decoded);
                    keep(std::move(bytes));
                    return true;
                }
                std::vector<char> decodedUri(uri.begin(), uri.end());
                decodedUri.push_back(0);
                cgltf_decode_uri(decodedUri.data());
                if (!confinedGltfRelativeUri(decodedUri.data(), gltfPath, blob.file))
                {
                    DE_LOG_WARN("GltfLoader: image URI escaped the document folder '{}'", uri);
                    blob.file.clear();
                    return false;
                }
                return true;
            }
            if (image->buffer_view)
            {
                const uint8_t* bytesIn = cgltf_buffer_view_data(image->buffer_view);
                if (!bytesIn)
                    return false;
                keep(std::vector<uint8_t>(bytesIn, bytesIn + image->buffer_view->size));
                return true;
            }
            return true;
        }

        void tryLoadTexture(const cgltf_texture_view& view, const std::filesystem::path& gltfPath, const cgltf_data* data, std::vector<GltfImageBytes>& decodedImages, GltfImageBlob& blob, int& imageIndex, const char* label)
        {
            imageIndex = -1;
            if (!view.texture || !view.texture->image)
                return;
            imageIndex      = static_cast<int>(cgltf_image_index(data, view.texture->image));
            blob.imageIndex = imageIndex;
            if (!loadImageBytes(view.texture->image, gltfPath, data, decodedImages, blob))
                DE_LOG_WARN("GltfLoader: failed to read {} texture", label);
        }

        void decomposeLocal(const Math::Matrix4f& m, Math::Vector3f& T, Math::Quaternion& R, Math::Vector3f& S)
        {
            T = m.GetTranslation();
            Math::Vector3f bx = m.GetBasisX();
            Math::Vector3f by = m.GetBasisY();
            Math::Vector3f bz = m.GetBasisZ();
            S = Math::Vector3f(bx.Magnitude(), by.Magnitude(), bz.Magnitude());
            if (S.x > Math::Epsilon)
                bx *= 1.0f / S.x;
            if (S.y > Math::Epsilon)
                by *= 1.0f / S.y;
            if (S.z > Math::Epsilon)
                bz *= 1.0f / S.z;
            Math::Matrix3f rot;
            rot.SetRow(0, bx);
            rot.SetRow(1, by);
            rot.SetRow(2, bz);
            R = Math::Quaternion::FromMatrix3(rot);
            R.Normalize();
        }

        void nodeLocalTRS(const cgltf_node* n, Math::Vector3f& T, Math::Quaternion& R, Math::Vector3f& S)
        {
            T = Math::Vector3f::ZERO;
            R = Math::Quaternion::IDENTITY;
            S = Math::Vector3f(1.0f, 1.0f, 1.0f);
            if (!n)
                return;
            if (n->has_translation || n->has_rotation || n->has_scale)
            {
                if (n->has_translation)
                    T = Math::Vector3f(n->translation[0], n->translation[1], n->translation[2]);
                if (n->has_rotation)
                    R = Math::Quaternion(n->rotation[3], n->rotation[0], n->rotation[1], n->rotation[2]);
                if (n->has_scale)
                    S = Math::Vector3f(n->scale[0], n->scale[1], n->scale[2]);
                return;
            }
            if (n->has_matrix)
                decomposeLocal(fromGltfMatrix(n->matrix), T, R, S);
        }

        bool unpackInfluences(const cgltf_primitive& gp, uint32_t jointCount, uint32_t vertexCount, MeshData& mesh, bool& warnedJoints1)
        {
            if (findAttr(gp, cgltf_attribute_type_joints, 1) || findAttr(gp, cgltf_attribute_type_weights, 1))
            {
                if (!warnedJoints1)
                {
                    DE_LOG_WARN("GltfLoader: JOINTS_1/WEIGHTS_1 ignored (v1 is 4 influences)");
                    warnedJoints1 = true;
                }
            }
            const cgltf_accessor* jAcc = findAttr(gp, cgltf_attribute_type_joints, 0);
            const cgltf_accessor* wAcc = findAttr(gp, cgltf_attribute_type_weights, 0);
            if (!jAcc || !wAcc || jAcc->count != vertexCount || wAcc->count != vertexCount)
            {
                DE_LOG_ERROR("GltfLoader: skinned primitive missing JOINTS_0/WEIGHTS_0");
                return false;
            }

            mesh.jointPacked.resize(vertexCount);
            mesh.weights.resize(vertexCount);
            for (uint32_t v = 0; v < vertexCount; ++v)
            {
                cgltf_uint joints[4]{};
                if (!cgltf_accessor_read_uint(jAcc, v, joints, 4))
                {
                    DE_LOG_ERROR("GltfLoader: failed to read JOINTS_0");
                    return false;
                }
                for (int k = 0; k < 4; ++k)
                {
                    if (joints[k] >= jointCount)
                    {
                        DE_LOG_ERROR("GltfLoader: JOINTS_0 index {} >= joint count {}", joints[k], jointCount);
                        return false;
                    }
                }
                mesh.jointPacked[v] = joints[0] | (joints[1] << 8) | (joints[2] << 16) | (joints[3] << 24);

                float w[4]{};
                if (!cgltf_accessor_read_float(wAcc, v, w, 4))
                {
                    DE_LOG_ERROR("GltfLoader: failed to read WEIGHTS_0");
                    return false;
                }
                const float sum = w[0] + w[1] + w[2] + w[3];
                if (sum > 1.0e-8f)
                {
                    const float inv = 1.0f / sum;
                    mesh.weights[v] = Math::Vector4f(w[0] * inv, w[1] * inv, w[2] * inv, w[3] * inv);
                }
                else
                {
                    mesh.jointPacked[v] = 0;
                    mesh.weights[v] = Math::Vector4f(1.0f, 0.0f, 0.0f, 0.0f);
                }
            }
            return true;
        }

        bool loadSkeleton(const cgltf_data* data, Skeleton& skel)
        {
            skel = Skeleton{};
            if (!data || data->skins_count == 0)
                return true;
            if (data->skins_count > 1)
                DE_LOG_WARN("GltfLoader: extra skins ignored (v1 uses the first skin)");

            const cgltf_skin* skin = &data->skins[0];
            const uint32_t jointCount = static_cast<uint32_t>(skin->joints_count);
            if (jointCount == 0 || jointCount > AnimPose::kMaxBones)
            {
                DE_LOG_ERROR("GltfLoader: skin has {} joints, max {}", jointCount, AnimPose::kMaxBones);
                return false;
            }

            std::unordered_map<const cgltf_node*, uint32_t> nodeToJoint;
            nodeToJoint.reserve(jointCount);
            skel.joints.resize(jointCount);
            for (uint32_t i = 0; i < jointCount; ++i)
            {
                const cgltf_node* jn = skin->joints[i];
                if (!jn)
                {
                    DE_LOG_ERROR("GltfLoader: skin joint {} is null", i);
                    return false;
                }
                nodeToJoint[jn] = i;
                Joint& j = skel.joints[i];
                j.name = (jn->name && jn->name[0]) ? jn->name : ("joint_" + std::to_string(i));
                nodeLocalTRS(jn, j.restT, j.restR, j.restS);
            }

            std::vector<Math::Matrix4f> nodeWorld(data->nodes_count);
            for (cgltf_size i = 0; i < data->nodes_count; ++i)
            {
                float world[16];
                cgltf_node_transform_world(&data->nodes[i], world);
                nodeWorld[i] = fromGltfMatrix(world);
            }

            auto nodeIndex = [&](const cgltf_node* n) -> int32_t {
                if (!n)
                    return -1;
                return static_cast<int32_t>(cgltf_node_index(data, n));
            };

            for (uint32_t i = 0; i < jointCount; ++i)
            {
                const cgltf_node* jn = skin->joints[i];
                Joint& j = skel.joints[i];
                j.parent = -1;
                for (const cgltf_node* p = jn->parent; p; p = p->parent)
                {
                    auto it = nodeToJoint.find(p);
                    if (it != nodeToJoint.end())
                    {
                        j.parent = static_cast<int32_t>(it->second);
                        break;
                    }
                }

                if (j.parent < 0)
                {
                    if (jn->parent)
                    {
                        const int32_t pi = nodeIndex(jn->parent);
                        if (pi >= 0)
                            j.ancestorBindWorld = nodeWorld[static_cast<size_t>(pi)];
                    }
                }
                else
                {
                    const cgltf_node* parentJointNode = skin->joints[static_cast<size_t>(j.parent)];
                    if (jn->parent == parentJointNode)
                    {
                        j.ancestorBindWorld = Math::Matrix4f();
                    }
                    else if (jn->parent)
                    {
                        const int32_t pi = nodeIndex(jn->parent);
                        const int32_t pji = nodeIndex(parentJointNode);
                        if (pi >= 0 && pji >= 0)
                            j.ancestorBindWorld = nodeWorld[static_cast<size_t>(pji)].Inverse() * nodeWorld[static_cast<size_t>(pi)];
                    }
                }
            }

            if (skin->skeleton)
            {
                auto it = nodeToJoint.find(skin->skeleton);
                skel.skeletonRoot = (it != nodeToJoint.end()) ? static_cast<int32_t>(it->second) : -1;
            }
            skel.rootMotionJoint = (skel.skeletonRoot >= 0) ? skel.skeletonRoot : 0;

            const cgltf_node* meshNode = nullptr;
            for (cgltf_size i = 0; i < data->nodes_count; ++i)
            {
                if (data->nodes[i].mesh && data->nodes[i].skin == skin)
                {
                    meshNode = &data->nodes[i];
                    break;
                }
            }
            if (meshNode)
            {
                const int32_t mi = nodeIndex(meshNode);
                if (mi >= 0)
                    skel.meshWorld = nodeWorld[static_cast<size_t>(mi)];
            }

            if (skin->inverse_bind_matrices)
            {
                const cgltf_accessor* ibmAcc = skin->inverse_bind_matrices;
                if (ibmAcc->count != jointCount)
                {
                    DE_LOG_ERROR("GltfLoader: IBM count {} != joint count {}", static_cast<uint32_t>(ibmAcc->count), jointCount);
                    return false;
                }
                std::vector<float> tmp(static_cast<size_t>(jointCount) * 16u);
                if (cgltf_accessor_unpack_floats(ibmAcc, tmp.data(), tmp.size()) != tmp.size())
                {
                    DE_LOG_ERROR("GltfLoader: failed to unpack inverse bind matrices");
                    return false;
                }
                for (uint32_t i = 0; i < jointCount; ++i)
                    skel.joints[i].inverseBind = fromGltfMatrix(&tmp[static_cast<size_t>(i) * 16u]) * skel.meshWorld;
            }
            else
            {
                DE_LOG_WARN("GltfLoader: missing inverseBindMatrices; using inverse rest world");
                for (uint32_t i = 0; i < jointCount; ++i)
                {
                    const int32_t ni = nodeIndex(skin->joints[i]);
                    const Math::Matrix4f restW = (ni >= 0) ? nodeWorld[static_cast<size_t>(ni)] : Math::Matrix4f();
                    skel.joints[i].inverseBind = restW.Inverse() * skel.meshWorld;
                }
            }

            skel.fkOrder.clear();
            skel.fkOrder.reserve(jointCount);
            std::vector<char> vis(jointCount, 0);
            auto visit = [&](auto&& self, uint32_t i) -> void {
                if (vis[i])
                    return;
                vis[i] = 1;
                const int32_t p = skel.joints[i].parent;
                if (p >= 0 && static_cast<uint32_t>(p) < jointCount)
                    self(self, static_cast<uint32_t>(p));
                skel.fkOrder.push_back(i);
            };
            for (uint32_t i = 0; i < jointCount; ++i)
                visit(visit, i);

            std::vector<Math::Vector3f> T(jointCount);
            std::vector<Math::Quaternion> R(jointCount);
            std::vector<Math::Vector3f> S(jointCount);
            for (uint32_t i = 0; i < jointCount; ++i)
            {
                T[i] = skel.joints[i].restT;
                R[i] = skel.joints[i].restR;
                S[i] = skel.joints[i].restS;
            }
            localToPalette(skel, T.data(), R.data(), S.data(), skel.restPose);
            for (uint32_t i = 0; i < jointCount && i < AnimPose::kMaxBones; ++i)
                skel.restPose.prevPalette[i] = skel.restPose.palette[i];
            return true;
        }

        void warnMorphOnce(bool& warned, const char* message)
        {
            if (warned)
                return;
            DE_LOG_WARN("{}", message);
            warned = true;
        }

        bool finiteVec3s(const std::vector<Math::Vector3f>& v)
        {
            for (const Math::Vector3f& p : v)
            {
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                    return false;
            }
            return true;
        }

        // True when the accessor is a finite VEC3 of vertexCount. Clears out on failure.
        bool readMorphVec3(const cgltf_accessor* acc, uint32_t vertexCount, std::vector<Math::Vector3f>& out)
        {
            out.clear();
            if (!acc)
                return false;
            if (acc->type != cgltf_type_vec3 || acc->count != vertexCount)
                return false;
            if (!unpackVec3(acc, out) || out.size() != vertexCount || !finiteVec3s(out))
            {
                out.clear();
                return false;
            }
            return true;
        }

        bool readChargedMorph(const cgltf_accessor* acc, uint32_t vertexCount, std::vector<Math::Vector3f>& dest, GltfLoadBudget& budget, bool& warned, const char* skipMessage)
        {
            if (!acc)
                return true;
            if (acc->type != cgltf_type_vec3 || acc->count != vertexCount)
            {
                if (!readMorphVec3(acc, vertexCount, dest))
                    warnMorphOnce(warned, skipMessage);
                return true;
            }
            if (!chargeMorph(budget, vertexCount))
                return false;
            if (!readMorphVec3(acc, vertexCount, dest))
                warnMorphOnce(warned, skipMessage);
            return true;
        }

        bool loadMorphTargets(const cgltf_node* node, const cgltf_mesh* mesh, const cgltf_primitive& gp, uint32_t vertexCount, MeshData& outMesh, bool& warned, GltfLoadBudget& budget)
        {
            outMesh.morphs.clear();
            outMesh.morphWeights.clear();
            if (!mesh || !gp.targets || gp.targets_count == 0 || vertexCount == 0)
                return !budget.failed;
            if (budget.failed)
                return false;

            cgltf_size keep = gp.targets_count;
            if (keep > kMaxMorphTargets)
            {
                warnMorphOnce(warned, "GltfLoader: morph targets capped at 256");
                keep = kMaxMorphTargets;
            }

            outMesh.morphs.resize(keep);
            outMesh.morphWeights.assign(keep, 0.0f);
            for (cgltf_size i = 0; i < keep; ++i)
            {
                if (node && node->weights && i < node->weights_count && std::isfinite(node->weights[i]))
                    outMesh.morphWeights[i] = node->weights[i];
                else if (mesh->weights && i < mesh->weights_count && std::isfinite(mesh->weights[i]))
                    outMesh.morphWeights[i] = mesh->weights[i];

                if (mesh->target_names && i < mesh->target_names_count && mesh->target_names[i] && mesh->target_names[i][0])
                    outMesh.morphs[i].name = mesh->target_names[i];

                const cgltf_morph_target& target = gp.targets[i];
                const cgltf_accessor* pos = findTargetAttr(target, cgltf_attribute_type_position);
                const cgltf_accessor* nrm = findTargetAttr(target, cgltf_attribute_type_normal);
                const cgltf_accessor* tan = findTargetAttr(target, cgltf_attribute_type_tangent);
                if (!readChargedMorph(pos, vertexCount, outMesh.morphs[i].positions, budget, warned, "GltfLoader: morph POSITION skipped"))
                    return false;
                if (!readChargedMorph(nrm, vertexCount, outMesh.morphs[i].normals, budget, warned, "GltfLoader: morph NORMAL skipped"))
                    return false;
                if (!readChargedMorph(tan, vertexCount, outMesh.morphs[i].tangents, budget, warned, "GltfLoader: morph TANGENT skipped"))
                    return false;
            }
            return true;
        }

        bool unpackAnimTimes(const cgltf_accessor* inAcc, std::vector<float>& times, const char*& failReason)
        {
            failReason = nullptr;
            times.clear();
            if (!inAcc || inAcc->count == 0 || inAcc->count > kMaxAnimKeys)
            {
                failReason = "keys";
                return false;
            }
            times.resize(inAcc->count);
            if (cgltf_accessor_unpack_floats(inAcc, times.data(), times.size()) != times.size())
            {
                failReason = "bad times";
                times.clear();
                return false;
            }
            for (size_t k = 0; k < times.size(); ++k)
            {
                if (!std::isfinite(times[k]) || times[k] < 0.0f || (k > 0 && times[k] <= times[k - 1]))
                {
                    failReason = "times order";
                    times.clear();
                    return false;
                }
            }
            return true;
        }

        bool pushMorphWeightChannel(const cgltf_data* data, const cgltf_animation_channel* ch, AnimationClip& clip, bool& warned, GltfLoadBudget& budget)
        {
            if (budget.failed)
                return false;
            if (!ch || !ch->target_node || !ch->target_node->mesh || !ch->sampler || !ch->sampler->input || !ch->sampler->output)
            {
                warnMorphOnce(warned, "GltfLoader: morph weight channel skipped");
                return true;
            }
            const cgltf_mesh* mesh = ch->target_node->mesh;
            if (mesh->primitives_count == 0 || mesh->primitives[0].targets_count == 0 || mesh->primitives[0].targets_count > kMaxMorphTargetsInFile)
            {
                warnMorphOnce(warned, "GltfLoader: morph weight channel skipped");
                return true;
            }
            const cgltf_size fileTargets = mesh->primitives[0].targets_count;

            AnimChannel ac;
            ac.path = AnimPath::Weights;
            ac.node = static_cast<int32_t>(cgltf_node_index(data, ch->target_node));
            if (ch->sampler->interpolation == cgltf_interpolation_type_step)
                ac.interp = AnimInterp::Step;
            else if (ch->sampler->interpolation == cgltf_interpolation_type_cubic_spline)
                ac.interp = AnimInterp::CubicSpline;
            else
                ac.interp = AnimInterp::Linear;

            const cgltf_accessor* inAcc = ch->sampler->input;
            const cgltf_accessor* outAcc = ch->sampler->output;
            const bool timesInRange = inAcc && inAcc->count > 0 && inAcc->count <= kMaxAnimKeys;
            if (timesInRange && !chargeAnim(budget, static_cast<uint64_t>(inAcc->count)))
                return false;
            const char* timeFail = nullptr;
            if (!unpackAnimTimes(inAcc, ac.times, timeFail))
            {
                if (timeFail && std::strcmp(timeFail, "keys") == 0)
                    DE_LOG_ERROR("GltfLoader: channel has {} keys, max {} — skipping", inAcc ? static_cast<uint32_t>(inAcc->count) : 0u, static_cast<uint32_t>(kMaxAnimKeys));
                else if (timeFail && std::strcmp(timeFail, "bad times") == 0)
                    DE_LOG_WARN("GltfLoader: skipped channel with bad times");
                else
                    DE_LOG_WARN("GltfLoader: skipped channel whose key times are not finite and strictly increasing");
                return true;
            }

            const uint64_t groups = (ac.interp == AnimInterp::CubicSpline) ? 3ull : 1ull;
            const uint64_t expected = static_cast<uint64_t>(inAcc->count) * groups * static_cast<uint64_t>(fileTargets);
            if (!outAcc || outAcc->type != cgltf_type_scalar || static_cast<uint64_t>(outAcc->count) != expected || expected > kMaxGltfAccessorCount)
            {
                logChannelValues(ac.interp);
                return true;
            }
            if (!chargeAnim(budget, expected))
                return false;
            std::vector<float> raw(static_cast<size_t>(expected));
            if (cgltf_accessor_unpack_floats(outAcc, raw.data(), raw.size()) != raw.size())
            {
                logChannelValues(ac.interp);
                return true;
            }
            for (const float v : raw)
            {
                if (!std::isfinite(v))
                {
                    DE_LOG_WARN("GltfLoader: skipped channel with non-finite values");
                    return true;
                }
            }

            const cgltf_size keep = (fileTargets > kMaxMorphTargets) ? kMaxMorphTargets : fileTargets;
            if (keep < fileTargets)
            {
                warnMorphOnce(warned, "GltfLoader: morph targets capped at 256");
                std::vector<float> packed(static_cast<size_t>(inAcc->count * groups * keep));
                for (cgltf_size key = 0; key < inAcc->count; ++key)
                {
                    for (uint64_t g = 0; g < groups; ++g)
                    {
                        const size_t src = static_cast<size_t>((key * groups + g) * static_cast<uint64_t>(fileTargets));
                        const size_t dst = static_cast<size_t>((key * groups + g) * keep);
                        std::memcpy(&packed[dst], &raw[src], sizeof(float) * static_cast<size_t>(keep));
                    }
                }
                raw.swap(packed);
            }

            ac.values = std::move(raw);
            if (!ac.times.empty())
                clip.duration = Math::Max(clip.duration, ac.times.back());
            clip.channels.push_back(std::move(ac));
            return true;
        }

        bool loadClips(const cgltf_data* data, const Skeleton& skel, std::vector<AnimationClip>& clips, bool& warnedMorph, GltfLoadBudget& budget)
        {
            clips.clear();
            if (budget.failed)
                return false;
            if (!data)
                return true;

            std::unordered_map<const cgltf_node*, uint32_t> nodeToJoint;
            if (data->skins_count > 0 && !skel.joints.empty())
            {
                const cgltf_skin* skin = &data->skins[0];
                for (cgltf_size i = 0; i < skin->joints_count; ++i)
                    nodeToJoint[skin->joints[i]] = static_cast<uint32_t>(i);
            }

            for (cgltf_size a = 0; a < data->animations_count; ++a)
            {
                const cgltf_animation* ga = &data->animations[a];
                AnimationClip clip;
                clip.name = (ga->name && ga->name[0]) ? ga->name : ("animation_" + std::to_string(a));
                for (cgltf_size c = 0; c < ga->channels_count; ++c)
                {
                    const cgltf_animation_channel* ch = &ga->channels[c];
                    if (budget.failed)
                        return false;
                    if (ch->target_path == cgltf_animation_path_type_weights)
                    {
                        if (!pushMorphWeightChannel(data, ch, clip, warnedMorph, budget))
                            return false;
                        continue;
                    }
                    if (!ch->target_node || !ch->sampler || !ch->sampler->input || !ch->sampler->output)
                        continue;
                    auto it = nodeToJoint.find(ch->target_node);
                    if (it == nodeToJoint.end())
                        continue;

                    AnimChannel ac;
                    ac.joint = it->second;
                    if (ch->target_path == cgltf_animation_path_type_translation)
                        ac.path = AnimPath::Translation;
                    else if (ch->target_path == cgltf_animation_path_type_rotation)
                        ac.path = AnimPath::Rotation;
                    else if (ch->target_path == cgltf_animation_path_type_scale)
                        ac.path = AnimPath::Scale;
                    else
                        continue;

                    if (ch->sampler->interpolation == cgltf_interpolation_type_step)
                        ac.interp = AnimInterp::Step;
                    else if (ch->sampler->interpolation == cgltf_interpolation_type_cubic_spline)
                        ac.interp = AnimInterp::CubicSpline;
                    else
                        ac.interp = AnimInterp::Linear;

                    const cgltf_accessor* inAcc = ch->sampler->input;
                    const cgltf_accessor* outAcc = ch->sampler->output;
                    const bool timesInRange = inAcc && inAcc->count > 0 && inAcc->count <= kMaxAnimKeys;
                    if (timesInRange && !chargeAnim(budget, static_cast<uint64_t>(inAcc->count)))
                        return false;
                    const char* timeFail = nullptr;
                    if (!unpackAnimTimes(inAcc, ac.times, timeFail))
                    {
                        if (timeFail && std::strcmp(timeFail, "keys") == 0)
                            DE_LOG_ERROR("GltfLoader: channel has {} keys, max {} — skipping", inAcc ? static_cast<uint32_t>(inAcc->count) : 0u, static_cast<uint32_t>(kMaxAnimKeys));
                        else if (timeFail && std::strcmp(timeFail, "bad times") == 0)
                            DE_LOG_WARN("GltfLoader: skipped channel with bad times");
                        else
                            DE_LOG_WARN("GltfLoader: skipped channel whose key times are not finite and strictly increasing");
                        continue;
                    }

                    const uint64_t comps = (ac.path == AnimPath::Rotation) ? 4ull : 3ull;
                    const uint64_t groups = (ac.interp == AnimInterp::CubicSpline) ? 3ull : 1ull;
                    const uint64_t expected = static_cast<uint64_t>(inAcc->count) * groups * comps;
                    if (!animationValuesMatch(outAcc, expected))
                    {
                        logChannelValues(ac.interp);
                        continue;
                    }
                    if (!chargeAnim(budget, expected))
                        return false;
                    std::vector<float> raw(static_cast<size_t>(expected));
                    if (cgltf_accessor_unpack_floats(outAcc, raw.data(), raw.size()) != raw.size())
                    {
                        logChannelValues(ac.interp);
                        continue;
                    }
                    bool valuesOk = true;
                    for (const float v : raw)
                        valuesOk = valuesOk && std::isfinite(v);
                    if (!valuesOk)
                    {
                        DE_LOG_WARN("GltfLoader: skipped channel with non-finite values");
                        continue;
                    }
                    if (ac.path == AnimPath::Rotation)
                    {
                        const int stride = (ac.interp == AnimInterp::CubicSpline) ? 12 : 4;
                        for (size_t k = 0; k + 3 < raw.size(); k += static_cast<size_t>(stride))
                        {
                            // glTF xyzw -> engine wxyz for each vec4 in the key (and tangents)
                            const int vecs = stride / 4;
                            for (int v = 0; v < vecs; ++v)
                            {
                                const size_t o = k + static_cast<size_t>(v) * 4u;
                                const float x = raw[o], y = raw[o + 1], z = raw[o + 2], w = raw[o + 3];
                                raw[o] = w;
                                raw[o + 1] = x;
                                raw[o + 2] = y;
                                raw[o + 3] = z;
                            }
                        }
                    }
                    ac.values = std::move(raw);
                    if (!ac.times.empty())
                        clip.duration = Math::Max(clip.duration, ac.times.back());
                    clip.channels.push_back(std::move(ac));
                }

                bool nameTaken = false;
                for (const AnimationClip& existing : clips)
                {
                    if (existing.name == clip.name)
                    {
                        nameTaken = true;
                        break;
                    }
                }
                if (nameTaken)
                {
                    DE_LOG_WARN("GltfLoader: duplicate clip name '{}'", clip.name);
                    clip.name += "_" + std::to_string(a);
                }
                clips.push_back(std::move(clip));
            }
            return true;
        }

        // D3D culls after the Y-down viewport, so FrontCounterClockwise keeps clockwise
        // triangles in Y-up space (the cross product opposes the outward normal).
        // glTF fronts are counter-clockwise. Swap those index pairs or the near side is culled.
        void windEngineFront(MeshData& mesh)
        {
            if (mesh.indices.size() < 3 || mesh.normals.size() != mesh.positions.size())
                return;
            double score = 0.0;
            const size_t n = mesh.positions.size();
            for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
            {
                const uint32_t i0 = mesh.indices[i];
                const uint32_t i1 = mesh.indices[i + 1];
                const uint32_t i2 = mesh.indices[i + 2];
                if (i0 >= n || i1 >= n || i2 >= n)
                    continue;
                const Math::Vector3f e1 = mesh.positions[i1] - mesh.positions[i0];
                const Math::Vector3f e2 = mesh.positions[i2] - mesh.positions[i0];
                const Math::Vector3f cr = e1.Cross(e2);
                const Math::Vector3f nn = mesh.normals[i0] + mesh.normals[i1] + mesh.normals[i2];
                score += static_cast<double>(cr.x) * nn.x + static_cast<double>(cr.y) * nn.y + static_cast<double>(cr.z) * nn.z;
            }
            if (score <= 0.0)
                return;
            for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
            {
                const uint32_t first = mesh.indices[i];
                mesh.indices[i]      = mesh.indices[i + 1];
                mesh.indices[i + 1]  = first;
            }
        }

        bool extractPrimitive(const cgltf_primitive& gp, const Math::Matrix4f& localToRoot, const std::filesystem::path& gltfPath, const cgltf_data* data, std::vector<GltfImageBytes>& decodedImages, bool skinned, uint32_t jointCount, bool& warnedJoints1, const cgltf_node* node, const cgltf_mesh* sourceMesh, bool& warnedMorph, GltfLoadBudget& budget, GltfCpuPrimitive& out)
        {
            if (budget.failed)
                return false;
            if (gp.type != cgltf_primitive_type_triangles)
            {
                DE_LOG_WARN("GltfLoader: skipping non-triangle primitive");
                return false;
            }
            const cgltf_accessor* posAcc = findAttr(gp, cgltf_attribute_type_position);
            if (!accessorCountAllowed(posAcc) || posAcc->type != cgltf_type_vec3)
            {
                DE_LOG_ERROR("GltfLoader: primitive missing POSITION");
                return false;
            }
            if (!chargeMesh(budget, posAcc->count, sizeof(Math::Vector3f)))
                return false;
            if (!unpackVec3(posAcc, out.mesh.positions))
            {
                DE_LOG_ERROR("GltfLoader: primitive missing POSITION");
                return false;
            }
            const uint32_t vertexCount = static_cast<uint32_t>(out.mesh.positions.size());
            if (!gp.indices)
            {
                if (!chargeMesh(budget, vertexCount, sizeof(uint32_t)))
                    return false;
            }
            else if (accessorCountAllowed(gp.indices))
            {
                if (!chargeMesh(budget, gp.indices->count, sizeof(uint32_t)))
                    return false;
            }
            if (!unpackIndices(gp.indices, vertexCount, out.mesh.indices))
            {
                DE_LOG_ERROR("GltfLoader: bad indices");
                return false;
            }
            const cgltf_accessor* nrmAcc = findAttr(gp, cgltf_attribute_type_normal);
            const bool nrmMatches = nrmAcc && nrmAcc->type == cgltf_type_vec3 && nrmAcc->count == vertexCount && accessorCountAllowed(nrmAcc);
            bool authoredNormals = false;
            if (nrmMatches)
            {
                if (!chargeMesh(budget, nrmAcc->count, sizeof(Math::Vector3f)))
                    return false;
                authoredNormals = unpackVec3(nrmAcc, out.mesh.normals) && out.mesh.normals.size() == vertexCount;
            }
            if (!authoredNormals)
            {
                if (!nrmMatches && !chargeMesh(budget, vertexCount, sizeof(Math::Vector3f)))
                    return false;
                detail::computeSmoothedNormals(out.mesh);
            }
            const cgltf_accessor* uvAcc = findAttr(gp, cgltf_attribute_type_texcoord, 0);
            const bool uvMatches = uvAcc && uvAcc->type == cgltf_type_vec2 && uvAcc->count == vertexCount && accessorCountAllowed(uvAcc);
            bool authoredUv = false;
            if (uvMatches)
            {
                if (!chargeMesh(budget, uvAcc->count, sizeof(Math::Vector2f)))
                    return false;
                authoredUv = unpackVec2(uvAcc, out.mesh.uvs) && out.mesh.uvs.size() == vertexCount;
            }
            if (!authoredUv)
            {
                if (!uvMatches && !chargeMesh(budget, vertexCount, sizeof(Math::Vector2f)))
                    return false;
                out.mesh.uvs.assign(vertexCount, Math::Vector2f(0.0f, 0.0f));
            }
            const cgltf_accessor* tanAcc = findAttr(gp, cgltf_attribute_type_tangent);
            const bool tanMatches = tanAcc && tanAcc->type == cgltf_type_vec4 && tanAcc->count == vertexCount && accessorCountAllowed(tanAcc);
            bool authoredTan = false;
            if (tanMatches)
            {
                if (!chargeMesh(budget, tanAcc->count, sizeof(Math::Vector4f)))
                    return false;
                authoredTan = unpackVec4(tanAcc, out.mesh.tangents) && out.mesh.tangents.size() == vertexCount;
            }
            if (!authoredTan)
            {
                if (!tanMatches && !chargeMesh(budget, vertexCount, sizeof(Math::Vector4f)))
                    return false;
                detail::computeTangents(out.mesh);
            }

            if (skinned)
            {
                const cgltf_accessor* jAcc = findAttr(gp, cgltf_attribute_type_joints, 0);
                const cgltf_accessor* wAcc = findAttr(gp, cgltf_attribute_type_weights, 0);
                if (jAcc && wAcc && jAcc->count == vertexCount && wAcc->count == vertexCount)
                {
                    if (!chargeMesh(budget, vertexCount, sizeof(uint32_t)))
                        return false;
                    if (!chargeMesh(budget, vertexCount, sizeof(Math::Vector4f)))
                        return false;
                }
                if (!unpackInfluences(gp, jointCount, vertexCount, out.mesh, warnedJoints1))
                    return false;
                out.skinned = true;
            }

            out.localToRoot    = localToRoot;
            out.baseColor[0]   = 1.0f;
            out.baseColor[1]   = 1.0f;
            out.baseColor[2]   = 1.0f;
            out.baseColor[3]   = 1.0f;
            out.metallic       = 0.0f;
            out.roughness      = 1.0f;
            out.normalScale    = 1.0f;
            out.ao             = 1.0f;
            out.alphaCutoff    = 0.5f;
            out.emissiveColor[0] = 1.0f;
            out.emissiveColor[1] = 1.0f;
            out.emissiveColor[2] = 1.0f;
            out.emissiveScalar   = 0.0f;
            out.albedoImageIndex  = -1;
            out.mrImageIndex      = -1;
            out.occImageIndex     = -1;
            out.normalImageIndex  = -1;
            out.emisImageIndex    = -1;
            out.materialIndex     = -1;
            out.materialName.clear();
            if (gp.material)
            {
                const cgltf_material* mat = gp.material;
                out.materialIndex = static_cast<int>(cgltf_material_index(data, mat));
                if (mat->name && mat->name[0])
                    out.materialName = mat->name;
                out.translucent = mat->alpha_mode == cgltf_alpha_mode_blend;
                out.alphaMode   = (mat->alpha_mode == cgltf_alpha_mode_blend)
                    ? MaterialAlphaMode::Blend
                    : (mat->alpha_mode == cgltf_alpha_mode_mask ? MaterialAlphaMode::Mask : MaterialAlphaMode::Opaque);
                out.doubleSided = mat->double_sided != 0;
                out.alphaCutoff = mat->alpha_cutoff;
                out.emissiveColor[0] = mat->emissive_factor[0];
                out.emissiveColor[1] = mat->emissive_factor[1];
                out.emissiveColor[2] = mat->emissive_factor[2];
                if (mat->has_pbr_metallic_roughness)
                {
                    const auto& pbr = mat->pbr_metallic_roughness;
                    out.baseColor[0] = pbr.base_color_factor[0];
                    out.baseColor[1] = pbr.base_color_factor[1];
                    out.baseColor[2] = pbr.base_color_factor[2];
                    out.baseColor[3] = pbr.base_color_factor[3];
                    out.metallic     = pbr.metallic_factor;
                    out.roughness    = pbr.roughness_factor;
                    tryLoadTexture(pbr.base_color_texture, gltfPath, data, decodedImages, out.albedo, out.albedoImageIndex, "baseColor");
                    tryLoadTexture(pbr.metallic_roughness_texture, gltfPath, data, decodedImages, out.metallicRoughness, out.mrImageIndex, "metallicRoughness");
                }
                if (mat->normal_texture.texture)
                    out.normalScale = mat->normal_texture.scale;
                tryLoadTexture(mat->normal_texture, gltfPath, data, decodedImages, out.normal, out.normalImageIndex, "normal");
                if (mat->occlusion_texture.texture)
                    out.ao = mat->occlusion_texture.scale;
                tryLoadTexture(mat->occlusion_texture, gltfPath, data, decodedImages, out.occlusion, out.occImageIndex, "occlusion");
                tryLoadTexture(mat->emissive_texture, gltfPath, data, decodedImages, out.emissive, out.emisImageIndex, "emissive");
                const bool anyFactor = out.emissiveColor[0] > 0.0f || out.emissiveColor[1] > 0.0f || out.emissiveColor[2] > 0.0f;
                out.emissiveScalar   = anyFactor ? 1.0f : 0.0f;
            }
            // Generated normals follow the file winding, so a flip would reverse a mesh that was already clockwise.
            if (authoredNormals)
                windEngineFront(out.mesh);
            out.morphNode = (node && data) ? static_cast<int32_t>(cgltf_node_index(data, node)) : -1;
            if (!loadMorphTargets(node, sourceMesh, gp, static_cast<uint32_t>(out.mesh.positions.size()), out.mesh, warnedMorph, budget))
                return false;
            return true;
        }

        bool gltfGraphWithinLimits(const cgltf_data* data)
        {
            if (!data)
                return false;
            if (data->nodes_count > kMaxGltfNodes)
            {
                DE_LOG_ERROR("GltfLoader: {} nodes, max {}", static_cast<uint32_t>(data->nodes_count), kMaxGltfNodes);
                return false;
            }
            for (cgltf_size i = 0; i < data->accessors_count; ++i)
            {
                if (data->accessors[i].count > kMaxGltfAccessorCount)
                {
                    DE_LOG_ERROR("GltfLoader: accessor count {} exceeds max {}", static_cast<uint32_t>(data->accessors[i].count), kMaxGltfAccessorCount);
                    return false;
                }
            }
            for (cgltf_size i = 0; i < data->nodes_count; ++i)
            {
                uint32_t depth = 0;
                for (const cgltf_node* parent = data->nodes[i].parent; parent; parent = parent->parent)
                {
                    ++depth;
                    if (depth > kMaxGltfNodeDepth)
                    {
                        DE_LOG_ERROR("GltfLoader: node chain deeper than {}", kMaxGltfNodeDepth);
                        return false;
                    }
                }
            }
            return true;
        }

        bool walkSceneNodes(const cgltf_node* const* roots, cgltf_size rootCount, const std::filesystem::path& gltfPath, const cgltf_data* data, std::vector<GltfImageBytes>& decodedImages, const cgltf_skin* primarySkin, uint32_t jointCount, bool& warnedJoints1, bool& warnedExtraSkin, bool& warnedMorph, GltfLoadBudget& budget, GltfCpuModel& out)
        {
            struct WalkItem
            {
                const cgltf_node* node  = nullptr;
                uint32_t          depth = 0;
            };
            std::vector<WalkItem> stack;
            stack.reserve(rootCount);
            for (cgltf_size i = rootCount; i > 0; --i)
            {
                if (roots[i - 1])
                    stack.push_back(WalkItem{ roots[i - 1], 0 });
            }

            while (!stack.empty())
            {
                const WalkItem item = stack.back();
                stack.pop_back();
                const cgltf_node* node = item.node;
                if (!node)
                    continue;
                if (item.depth > kMaxGltfNodeDepth)
                {
                    DE_LOG_ERROR("GltfLoader: node chain deeper than {}", kMaxGltfNodeDepth);
                    return false;
                }

                float world[16];
                cgltf_node_transform_world(node, world);
                Math::Matrix4f localToRoot = fromGltfMatrix(world);
                if (node->mesh)
                {
                    bool skinned = false;
                    if (node->skin)
                    {
                        if (primarySkin && node->skin != primarySkin)
                        {
                            if (!warnedExtraSkin)
                            {
                                DE_LOG_WARN("GltfLoader: primitives using non-primary skins skipped");
                                warnedExtraSkin = true;
                            }
                        }
                        else if (primarySkin && jointCount > 0)
                        {
                            skinned     = true;
                            localToRoot = out.skeleton.meshWorld;
                        }
                        else if (node->skin && !primarySkin)
                        {
                            DE_LOG_ERROR("GltfLoader: skinned node without a loaded skin");
                        }
                    }
                    if (!(node->skin && primarySkin && node->skin != primarySkin))
                    {
                        for (cgltf_size i = 0; i < node->mesh->primitives_count; ++i)
                        {
                            if (budget.failed)
                                return false;
                            GltfCpuPrimitive prim;
                            if (extractPrimitive(node->mesh->primitives[i], localToRoot, gltfPath, data, decodedImages, skinned, jointCount, warnedJoints1, node, node->mesh, warnedMorph, budget, prim))
                            {
                                if (node->mesh->name && node->mesh->name[0])
                                    prim.meshName = node->mesh->name;
                                else if (node->name && node->name[0])
                                    prim.meshName = node->name;
                                out.primitives.push_back(std::move(prim));
                            }
                            else if (budget.failed)
                                return false;
                        }
                    }
                }
                for (cgltf_size i = node->children_count; i > 0; --i)
                {
                    if (node->children[i - 1])
                        stack.push_back(WalkItem{ node->children[i - 1], item.depth + 1 });
                }
            }
            return true;
        }
    } // namespace

    bool parseGltfFile(const std::filesystem::path& path, GltfCpuModel& out)
    {
        out = GltfCpuModel{};
        if (path.empty())
        {
            DE_LOG_ERROR("GltfLoader: empty path");
            return false;
        }

        const std::string pathUtf8 = Dark::pathUtf8(path);
        std::filesystem::path folder = path.parent_path();
        if (folder.empty())
        {
            std::error_code ec;
            folder = std::filesystem::current_path(ec);
            if (ec || folder.empty())
            {
                DE_LOG_ERROR("GltfLoader: cannot resolve document folder for '{}'", pathUtf8);
                return false;
            }
        }
        const std::string folderUtf8 = Dark::pathUtf8(folder);
        cgltf_options options{};
        options.file.read      = &confinedGltfFileRead;
        options.file.user_data = const_cast<char*>(folderUtf8.c_str());
        cgltf_data*   data = nullptr;
        cgltf_result  r    = cgltf_parse_file(&options, pathUtf8.c_str(), &data);
        if (r != cgltf_result_success || !data)
        {
            DE_LOG_ERROR("GltfLoader: parse failed '{}' ({})", pathUtf8, static_cast<int>(r));
            return false;
        }
        r = cgltf_load_buffers(&options, data, pathUtf8.c_str());
        if (r != cgltf_result_success)
        {
            DE_LOG_ERROR("GltfLoader: load buffers failed '{}' ({})", pathUtf8, static_cast<int>(r));
            cgltf_free(data);
            return false;
        }
        r = cgltf_validate(data);
        if (r != cgltf_result_success)
        {
            DE_LOG_ERROR("GltfLoader: validate failed '{}' ({})", pathUtf8, static_cast<int>(r));
            cgltf_free(data);
            return false;
        }
        if (!gltfGraphWithinLimits(data))
        {
            cgltf_free(data);
            return false;
        }

        if (data->asset.generator)
            out.generator = data->asset.generator;

        if (!loadSkeleton(data, out.skeleton))
        {
            cgltf_free(data);
            out = GltfCpuModel{};
            return false;
        }

        const cgltf_skin* primarySkin = (data->skins_count > 0) ? &data->skins[0] : nullptr;
        const uint32_t jointCount = static_cast<uint32_t>(out.skeleton.joints.size());
        bool warnedJoints1 = false;
        bool warnedExtraSkin = false;
        bool warnedMorph = false;
        GltfLoadBudget budget;
        std::vector<GltfImageBytes> decodedImages(data->images_count);

        if (data->scene)
        {
            if (!walkSceneNodes(data->scene->nodes, data->scene->nodes_count, path, data, decodedImages, primarySkin, jointCount, warnedJoints1, warnedExtraSkin, warnedMorph, budget, out))
            {
                cgltf_free(data);
                out = GltfCpuModel{};
                return false;
            }
        }
        else
        {
            std::vector<const cgltf_node*> roots;
            for (cgltf_size i = 0; i < data->nodes_count; ++i)
            {
                if (!data->nodes[i].parent)
                    roots.push_back(&data->nodes[i]);
            }
            if (!walkSceneNodes(roots.data(), roots.size(), path, data, decodedImages, primarySkin, jointCount, warnedJoints1, warnedExtraSkin, warnedMorph, budget, out))
            {
                cgltf_free(data);
                out = GltfCpuModel{};
                return false;
            }
        }

        if (out.primitives.empty() && !budget.failed)
        {
            const Math::Matrix4f identity;
            bool dummy = false;
            for (cgltf_size m = 0; m < data->meshes_count && !budget.failed; ++m)
            {
                for (cgltf_size p = 0; p < data->meshes[m].primitives_count && !budget.failed; ++p)
                {
                    GltfCpuPrimitive prim;
                    if (extractPrimitive(data->meshes[m].primitives[p], identity, path, data, decodedImages, false, 0, dummy, nullptr, &data->meshes[m], warnedMorph, budget, prim))
                        out.primitives.push_back(std::move(prim));
                }
            }
        }
        if (budget.failed)
        {
            cgltf_free(data);
            out = GltfCpuModel{};
            return false;
        }

        if (!loadClips(data, out.skeleton, out.clips, warnedMorph, budget))
        {
            cgltf_free(data);
            out = GltfCpuModel{};
            return false;
        }

        cgltf_free(data);
        if (out.primitives.empty())
        {
            DE_LOG_ERROR("GltfLoader: no triangle primitives in '{}'", pathUtf8);
            return false;
        }
        DE_LOG_INFO("GltfLoader: '{}' ({} primitives, {} joints, {} clips)", pathUtf8, out.primitives.size(), jointCount, out.clips.size());
        return true;
    }

} // namespace Dark
