#include "Save/SaveSystem.h"
#include "Save/SaveMigrations.h"
#include "Scene/SceneId.h"
#include "ContentDb/ContentDb.h"

#include "Core/Log.h"
#include "Core/ConfinedPath.h"
#include "Core/Version.h"
#include "ECS/Persist.h"
#include "ECS/World.h"
#include "Network/NetTypes.h"
#include "Save/AtomicFile.h"
#include "Save/PersistentId.h"
#include "Save/ProgressComponents.h"
#include "Save/SaveBinding.h"
#include "Save/SaveJson.h"
#include "Save/SavePaths.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace Dark::Save
{
    namespace
    {
        struct CompRef
        {
            const PersistFns* fns = nullptr;
            void*             ptr = nullptr;
            EntityID          id  = 0;
        };

        struct SavedEntity
        {
            uint64_t                 pid = 0;
            PersistOrigin            origin = PersistOrigin::Authored;
            std::string              archetype;
            const nlohmann::ordered_json* components = nullptr;
            SavePose                 pose{};
        };

        void visitCollect(EntityID id, void* component, void* user)
        {
            auto* pack = static_cast<std::pair<std::vector<CompRef>*, const PersistFns*>*>(user);
            if (!pack || !pack->second || !component)
                return;
            if (pack->second->include && !pack->second->include(component))
                return;
            pack->first->push_back(CompRef{ pack->second, component, id });
        }

        // Invalid UTF-8 in a string becomes U+FFFD. The default strict handler throws, which is
        // std::abort() with exceptions off: a bad scene path or name would kill the process mid-save.
        std::string dumpJson(const nlohmann::ordered_json& value, int indent)
        {
            return value.dump(indent, ' ', false, nlohmann::ordered_json::error_handler_t::replace);
        }

        // text as dumpJson writes it, so an identity compared against a loaded file matches it.
        std::string utf8AsDumped(const std::string& text)
        {
            const nlohmann::ordered_json back = nlohmann::ordered_json::parse(dumpJson(nlohmann::ordered_json(text), -1), nullptr, false);
            return back.is_string() ? back.get<std::string>() : std::string{};
        }

        std::string trimDisplay(std::string_view text)
        {
            if (text.size() <= static_cast<size_t>(kMaxDisplayBytes))
                return std::string(text);
            size_t n = static_cast<size_t>(kMaxDisplayBytes);
            while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80)
                --n;
            return std::string(text.substr(0, n));
        }

        std::string utcNow()
        {
            SYSTEMTIME st{};
            GetSystemTime(&st);
            return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}Z", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        }

        const nlohmann::ordered_json* findChild(const nlohmann::ordered_json& obj, const char* key)
        {
            if (!obj.is_object() || !key)
                return nullptr;
            const auto it = obj.find(key);
            if (it == obj.end())
                return nullptr;
            return &(*it);
        }

        bool readText(const nlohmann::ordered_json& obj, const char* key, std::string& out)
        {
            const auto* node = findChild(obj, key);
            if (!node)
                return false;
            const auto* text = node->get_ptr<const std::string*>();
            if (!text)
                return false;
            out = *text;
            return true;
        }

        double playTimeOf(World& world)
        {
            double seconds = 0.0;
            world.each<WorldClockComponent>([&seconds](Entity, WorldClockComponent& clock) {
                seconds = clock.playTimeSec;
            });
            return seconds;
        }

        bool skipped(const SaveHost& host, World& world, Entity e)
        {
            return host.skipEntity && host.skipEntity(host.user, world, e);
        }

        void destroySaved(const SaveHost& host, World& world, Entity e)
        {
            if (!e.valid() || !world.alive(e))
                return;
            if (host.destroyEntity)
                host.destroyEntity(host.user, world, e);
            else
                world.destroyEntity(e);
        }

        void readPose(const nlohmann::ordered_json& components, SavePose& pose)
        {
            const auto* node = findChild(components, "Transform");
            if (!node || !node->is_object())
                return;
            SaveReader in(*node, nullptr);
            Math::Vector3f pos = pose.position;
            Math::Quaternion rot = pose.rotation;
            Math::Vector3f scl = pose.scale;
            if (!in.vec3("pos", pos, kMaxAbsPosition) || !in.quat("rot", rot) || !in.vec3("scl", scl, kMaxAbsPosition))
                return;
            if (scl.x < kMinScale || scl.y < kMinScale || scl.z < kMinScale
                || scl.x > kMaxAbsScale || scl.y > kMaxAbsScale || scl.z > kMaxAbsScale)
                return;
            pose.position = pos;
            pose.rotation = rot;
            pose.scale    = scl;
        }

        struct LoadedSave
        {
            std::vector<std::string>     removed;
            std::vector<SavedEntity>     rows;
            std::unordered_set<uint64_t> fileIds;
        };

        // Pointers in rows alias `root`.
        SaveResult readSavedRows(const nlohmann::ordered_json& root, LoadedSave& loaded)
        {
            loaded = {};
            const auto* payload = findChild(root, "payload");
            if (!payload)
                return SaveResult::BadFormat;

            if (const auto* list = findChild(*payload, "removed"))
            {
                if (!list->is_array())
                    return SaveResult::BadFormat;
                for (auto it = list->begin(); it != list->end(); ++it)
                {
                    const auto* text = it->get_ptr<const std::string*>();
                    uint64_t    pid  = 0;
                    if (!text || !fromHex16(*text, pid))
                        return SaveResult::BadFormat;
                    loaded.removed.push_back(*text);
                }
            }

            if (const auto* list = findChild(*payload, "entities"))
            {
                if (!list->is_array())
                    return SaveResult::BadFormat;
                if (static_cast<int>(list->size()) > kMaxEntities)
                    return SaveResult::LimitExceeded;
                for (auto it = list->begin(); it != list->end(); ++it)
                {
                    if (!it->is_object())
                        return SaveResult::BadFormat;
                    std::string hex;
                    if (!readText(*it, "id", hex))
                        return SaveResult::BadFormat;
                    uint64_t pid = 0;
                    if (!fromHex16(hex, pid))
                        return SaveResult::BadFormat;
                    if (!loaded.fileIds.insert(pid).second)
                        return SaveResult::DuplicateId;
                    SavedEntity row;
                    row.pid = pid;
                    std::string origin;
                    if (readText(*it, "origin", origin))
                    {
                        if (origin.size() > static_cast<size_t>(kMaxStringBytes))
                            return SaveResult::BadFormat;
                        tryParsePersistOrigin(origin, row.origin);
                    }
                    if (readText(*it, "archetype", row.archetype) && row.archetype.size() > static_cast<size_t>(kMaxStringBytes))
                        return SaveResult::BadFormat;
                    row.components = findChild(*it, "components");
                    if (row.components && !row.components->is_object())
                        return SaveResult::BadFormat;
                    if (row.components)
                        readPose(*row.components, row.pose);
                    loaded.rows.push_back(std::move(row));
                }
            }
            return SaveResult::Ok;
        }
    } // namespace

    struct SaveSystem::Impl
    {
        // What checkEnvelope compares a file against, copied on the main thread so the worker
        // can check a file without touching the package list or the identity setters.
        struct EnvelopeContext
        {
            std::string              hostId;
            std::string              scenePath;
            std::string              sceneHash;
            std::string              procedural;
            std::vector<SceneIdRoot> roots;
            bool                     anyPackages = false;
            std::vector<std::string> enabledPackages;
        };

        struct Job
        {
            enum class Op
            {
                None,
                Save,
                Load
            };
            Op                    op = Op::None;
            std::string           bytes;
            std::filesystem::path path;
            SaveKind              kind     = SaveKind::Manual;
            uint32_t              worldGen = 0;
            EnvelopeContext       envelope;  // load: checked on the worker
            nlohmann::ordered_json root;     // load: the parsed, checked document
        };

        struct Intent
        {
            bool                                      active  = false;
            bool                                      loading = false;
            bool                                      waiting = false;
            SaveKind                                  kind    = SaveKind::Quick;
            std::string                               display;
            std::string                               fileName;
            std::chrono::steady_clock::time_point     since{};
        };

        SaveHost                         host{};
        std::string                      scenePath;
        std::string                      sceneHash;
        std::string                      procedural;
        std::unordered_set<uint64_t>     baseline;
        // legacyId -> primary id, when that legacy id is not some other entity's primary.
        std::unordered_map<uint64_t, uint64_t> legacyOf;
        SaveResult                       last = SaveResult::Ok;
        std::mutex                       mu;
        std::condition_variable          cv;
        std::thread                      thread;
        bool                             stop     = false;
        bool                             hasJob   = false;
        bool                             hasDone  = false;
        bool                             inflight = false;
        Job                              job;
        Job                              done;
        SaveResult                       doneResult = SaveResult::Ok;
        Intent                           intent;

        ~Impl()
        {
            {
                std::lock_guard<std::mutex> lock(mu);
                stop = true;
            }
            cv.notify_all();
            if (thread.joinable())
                thread.join();
        }

        void ensureThread()
        {
            if (thread.joinable())
                return;
            thread = std::thread([this] { loop(); });
        }

        void loop()
        {
            for (;;)
            {
                Job next;
                {
                    std::unique_lock<std::mutex> lock(mu);
                    cv.wait(lock, [this] { return stop || hasJob; });
                    if (stop && !hasJob)
                        return;
                    next   = std::move(job);
                    hasJob = false;
                }
                SaveResult result = SaveResult::Ok;
                if (next.op == Job::Op::Save)
                {
                    result = writeAtomic(next.path, next.bytes);
                    next.bytes.clear();
                    next.bytes.shrink_to_fit();
                }
                else if (next.op == Job::Op::Load)
                {
                    result = readCapped(next.path, next.bytes, kMaxFileBytes);
                    if (result == SaveResult::Ok && !parseDocument(next.bytes, next.root, result))
                        next.root = nullptr;
                    else if (result == SaveResult::Ok)
                        result = checkEnvelope(next.root, next.envelope, next.bytes);
                    next.bytes.clear();
                    next.bytes.shrink_to_fit();
                }
                {
                    std::lock_guard<std::mutex> lock(mu);
                    done       = std::move(next);
                    doneResult = result;
                    hasDone    = true;
                }
            }
        }

        int role() const
        {
            return host.netRole ? host.netRole(host.user) : 0;
        }

        uint32_t peers() const
        {
            return host.peerCount ? host.peerCount(host.user) : 0;
        }

        bool allowSave(SaveResult& why) const
        {
            const int net = role();
            if (net == static_cast<int>(NetRole::Joining) || net == static_cast<int>(NetRole::Client))
            {
                why = SaveResult::NotHost;
                return false;
            }
            if (host.canSaveNow && !host.canSaveNow(host.user, why))
            {
                if (why == SaveResult::Ok)
                    why = SaveResult::UnsafeMoment;
                return false;
            }
            why = SaveResult::Ok;
            return true;
        }

        SaveResult allowLoad() const
        {
            const int net = role();
            if (net == static_cast<int>(NetRole::Joining) || net == static_cast<int>(NetRole::Client))
                return SaveResult::NotHost;
            if (net == static_cast<int>(NetRole::Host) && peers() > 0)
                return SaveResult::NotHost;
            return SaveResult::Ok;
        }

        // legacyAliases also maps each legacyId to its entity, unless that value is some entity's id.
        void indexIds(World& world, std::unordered_map<uint32_t, uint64_t>& toPid, std::unordered_map<uint64_t, Entity>& toEntity, bool legacyAliases = false)
        {
            std::unordered_set<uint64_t> seen;
            world.each<PersistentIdComponent>([&](Entity e, PersistentIdComponent& id) {
                if (static_cast<uint64_t>(id.id) == 0 || skipped(host, world, e))
                    return;
                const uint64_t pid = static_cast<uint64_t>(id.id);
                if (!seen.insert(pid).second)
                {
                    DE_LOG_ERROR("Save: duplicate persistent id {}", toHex16(pid));
                    return;
                }
                toPid.emplace(e.id(), pid);
                toEntity.emplace(pid, e);
            });
            if (!legacyAliases)
                return;
            world.each<PersistentIdComponent>([&](Entity e, PersistentIdComponent& id) {
                const uint64_t legacy = static_cast<uint64_t>(id.legacyId);
                if (legacy == 0 || static_cast<uint64_t>(id.id) == 0 || skipped(host, world, e))
                    return;
                toEntity.try_emplace(legacy, e);
            });
        }

        SaveResult buildDocument(World& world, SaveKind kind, std::string_view display, std::string& jsonOut)
        {
            if (host.beforeCapture)
                host.beforeCapture(host.user, world);

            std::unordered_map<uint32_t, uint64_t> toPid;
            std::unordered_map<uint64_t, Entity>   toEntity;
            indexIds(world, toPid, toEntity);
            if (static_cast<int>(toEntity.size()) > kMaxEntities)
                return SaveResult::LimitExceeded;

            std::vector<CompRef> refs;
            world.forEachPool([&](IComponentPool& pool) {
                const PersistFns* fns = pool.persist();
                if (!fns || !fns->capture || !fns->key)
                    return;
                std::pair<std::vector<CompRef>*, const PersistFns*> pack{ &refs, fns };
                pool.visit(&visitCollect, &pack);
            });

            std::unordered_map<uint32_t, std::vector<CompRef>> byEntity;
            for (const CompRef& ref : refs)
            {
                if (!toPid.contains(ref.id))
                    continue;
                byEntity[ref.id].push_back(ref);
            }

            std::unordered_set<uint64_t> present;
            present.reserve(toEntity.size() * 2);
            for (const auto& [pid, entity] : toEntity)
                present.insert(pid);
            world.each<PersistentIdComponent>([&](Entity, PersistentIdComponent& id) {
                const uint64_t pid    = static_cast<uint64_t>(id.id);
                const uint64_t legacy = static_cast<uint64_t>(id.legacyId);
                if (pid == 0 || legacy == 0 || !toEntity.contains(pid))
                    return;
                present.insert(legacy);
            });
            std::vector<uint64_t> removed;
            for (uint64_t id : baseline)
            {
                if (!present.contains(id))
                    removed.push_back(id);
            }
            std::sort(removed.begin(), removed.end());

            std::vector<std::pair<std::string, EntityID>> order;
            order.reserve(toEntity.size());
            for (const auto& [pid, entity] : toEntity)
                order.push_back({ toHex16(pid), entity.id() });
            std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

            int                    sanitized = 0;
            int                    componentCount = 0;
            nlohmann::ordered_json payload = nlohmann::ordered_json::object();
            nlohmann::ordered_json removedJson = nlohmann::ordered_json::array();
            for (uint64_t id : removed)
                removedJson.push_back(toHex16(id));
            payload["removed"] = std::move(removedJson);

            nlohmann::ordered_json entities = nlohmann::ordered_json::array();
            for (const auto& [hex, entityId] : order)
            {
                const auto live = toEntity.find(fromHexOrZero(hex));
                if (live == toEntity.end())
                    continue;
                const PersistentIdComponent* pid = world.get<PersistentIdComponent>(live->second);
                if (!pid)
                    continue;
                auto comps = byEntity.find(entityId);
                std::vector<CompRef> local;
                if (comps != byEntity.end())
                    local = comps->second;
                std::sort(local.begin(), local.end(), [](const CompRef& a, const CompRef& b) {
                    if (a.fns->order != b.fns->order)
                        return a.fns->order < b.fns->order;
                    return std::strcmp(a.fns->key, b.fns->key) < 0;
                });

                nlohmann::ordered_json components = nlohmann::ordered_json::object();
                for (const CompRef& ref : local)
                {
                    if (components.contains(ref.fns->key))
                        continue;
                    nlohmann::ordered_json obj = nlohmann::ordered_json::object();
                    obj["v"] = ref.fns->version;
                    SaveWriter writer(obj, &toPid);
                    writer.shareSanitize(&sanitized);
                    ref.fns->capture(ref.ptr, &writer);
                    components[ref.fns->key] = std::move(obj);
                    ++componentCount;
                }

                nlohmann::ordered_json row = nlohmann::ordered_json::object();
                row["id"]         = hex;
                row["origin"]     = persistOriginName(pid->origin);
                row["archetype"]  = std::string(pid->archetype);
                row["components"] = std::move(components);
                entities.push_back(std::move(row));
            }
            payload["entities"] = std::move(entities);

            nlohmann::ordered_json root = nlohmann::ordered_json::object();
            root["format"] = "DarkEngine6.Save";
            root["schema"] = kSchema;
            nlohmann::ordered_json engine = nlohmann::ordered_json::object();
            engine["version"] = kEngineVersion;
            engine["git"]     = kEngineGit;
            root["engine"] = std::move(engine);
            root["host"] = host.id ? host.id : "";
            root["kind"] = toString(kind);
            root["saveId"] = toHex16(static_cast<uint64_t>(UUID{}));
            root["displayName"] = trimDisplay(display);
            root["savedAtUtc"] = utcNow();
            root["playTimeSec"] = playTimeOf(world);
            nlohmann::ordered_json scene = nlohmann::ordered_json::object();
            scene["path"]        = scenePath;
            scene["hash"]        = sceneHash;
            scene["procedural"]  = procedural;
            root["scene"] = std::move(scene);
            nlohmann::ordered_json packages = nlohmann::ordered_json::array();
            for (const ContentPackage& package : contentPackages())
            {
                if (!package.enabled)
                    continue;
                nlohmann::ordered_json row = nlohmann::ordered_json::object();
                row["id"]      = package.id;
                row["version"] = package.version;
                packages.push_back(std::move(row));
            }
            root["packages"] = std::move(packages);
            root["thumbnail"] = nullptr;
            nlohmann::ordered_json counts = nlohmann::ordered_json::object();
            counts["entities"]   = static_cast<int>(order.size());
            counts["components"] = componentCount;
            counts["sanitized"]  = sanitized;
            root["counts"] = std::move(counts);
            root["payload"] = std::move(payload);
            // Placeholders in integrity are filled from the dumped payload span so the payload is
            // serialized once and the hash covers exactly the bytes in the file.
            nlohmann::ordered_json integrity = nlohmann::ordered_json::object();
            integrity["algo"]    = "fnv1a64";
            integrity["payload"] = "0000000000000000";
            integrity["bytes"]   = static_cast<uint64_t>(0);
            root["integrity"] = std::move(integrity);

            jsonOut = dumpJson(root, 2);
            std::string_view raw;
            if (!rootPayloadBytes(jsonOut, raw))
                return SaveResult::BadFormat;
            const std::string digest = toHex16(fnv1a64(raw.data(), raw.size()));
            const size_t      integ  = jsonOut.rfind("\"integrity\"");
            if (integ == std::string::npos)
                return SaveResult::BadFormat;
            const size_t hashAt = jsonOut.find("\"payload\": \"0000000000000000\"", integ);
            if (hashAt == std::string::npos)
                return SaveResult::BadFormat;
            jsonOut.replace(hashAt + 12, 16, digest); // after `"payload": "`
            const size_t bytesAt = jsonOut.find("\"bytes\": 0", integ);
            if (bytesAt == std::string::npos)
                return SaveResult::BadFormat;
            const size_t after = bytesAt + 9; // after `"bytes": `
            if (after >= jsonOut.size() || jsonOut[after] != '0' || (after + 1 < jsonOut.size() && jsonOut[after + 1] >= '0' && jsonOut[after + 1] <= '9'))
                return SaveResult::BadFormat;
            jsonOut.replace(after, 1, std::to_string(raw.size()));
            return SaveResult::Ok;
        }

        EnvelopeContext envelopeContext() const
        {
            EnvelopeContext ctx;
            ctx.hostId      = host.id ? host.id : "";
            ctx.scenePath   = scenePath;
            ctx.sceneHash   = sceneHash;
            ctx.procedural  = procedural;
            ctx.roots       = currentSceneIdRoots();
            ctx.anyPackages = !contentPackages().empty();
            for (const ContentPackage& package : contentPackages())
            {
                if (package.enabled)
                    ctx.enabledPackages.push_back(package.id);
            }
            return ctx;
        }

        static uint64_t fromHexOrZero(const std::string& hex)
        {
            uint64_t value = 0;
            fromHex16(hex, value);
            return value;
        }

        // Runs on the worker for queued loads: reads only root and ctx.
        static SaveResult checkEnvelope(nlohmann::ordered_json& root, const EnvelopeContext& ctx, std::string_view sourceText)
        {
            const auto* format = findChild(root, "format");
            const auto* formatText = format ? format->get_ptr<const std::string*>() : nullptr;
            if (!formatText || *formatText != "DarkEngine6.Save")
                return SaveResult::BadFormat;

            const auto* schema = findChild(root, "schema");
            double schemaValue = 0.0;
            if (!schema || !readJsonNumber(*schema, schemaValue))
                return SaveResult::BadFormat;
            if (!std::isfinite(schemaValue) || schemaValue != std::floor(schemaValue) || schemaValue < 0.0
                || schemaValue > 1000000.0)
                return SaveResult::BadFormat;
            const int fromSchema = static_cast<int>(schemaValue);
            if (fromSchema > kSchema)
                return SaveResult::SchemaTooNew;
            if (!migrateEnvelope(root, fromSchema))
                return SaveResult::MigrationFailed;

            std::string fileHost;
            readText(root, "host", fileHost);
            if (fileHost != ctx.hostId)
                return SaveResult::SceneMismatch;

            const auto* scene = findChild(root, "scene");
            if (!scene || !scene->is_object())
                return SaveResult::BadFormat;
            std::string filePath;
            std::string fileHash;
            std::string fileProc;
            readText(*scene, "path", filePath);
            readText(*scene, "hash", fileHash);
            readText(*scene, "procedural", fileProc);
            // Saves before the content-relative id carried "" (Sandbox) or an absolute
            // path. An absolute path normalizes to its id; "" is taken only by the default level.
            if (!sceneIdAcceptsResolved(filePath, ctx.scenePath, ctx.roots) || fileProc != ctx.procedural)
                return SaveResult::SceneMismatch;
            if (!fileHash.empty() && !ctx.sceneHash.empty() && fileHash != ctx.sceneHash)
                DE_LOG_WARN("Save: scene hash differs; continuing");
            if (const auto* packages = findChild(root, "packages"); packages && packages->is_array() && ctx.anyPackages)
            {
                for (auto it = packages->begin(); it != packages->end(); ++it)
                {
                    if (!it->is_object())
                        continue;
                    std::string id;
                    readText(*it, "id", id);
                    if (id.empty())
                        continue;
                    const bool found = std::find(ctx.enabledPackages.begin(), ctx.enabledPackages.end(), id) != ctx.enabledPackages.end();
                    if (!found)
                        DE_LOG_WARN("Save: package '{}' is not loaded; its entities stay as placeholders", id);
                }
            }

            const auto* payload = findChild(root, "payload");
            if (!payload || !payload->is_object())
                return SaveResult::BadFormat;
            const auto* integrity = findChild(root, "integrity");
            if (!integrity || !integrity->is_object())
                return SaveResult::BadFormat;
            std::string algo;
            std::string expect;
            if (!readText(*integrity, "algo", algo) || algo != "fnv1a64" || !readText(*integrity, "payload", expect))
                return SaveResult::BadFormat;
            const auto* bytes = findChild(*integrity, "bytes");
            double byteCount = 0.0;
            if (!bytes || !readJsonNumber(*bytes, byteCount))
                return SaveResult::BadFormat;
            if (!std::isfinite(byteCount) || byteCount < 0.0 || byteCount != std::floor(byteCount)
                || byteCount > static_cast<double>(kMaxFileBytes))
                return SaveResult::ChecksumMismatch;
            const uint64_t declaredBytes = static_cast<uint64_t>(byteCount);
            auto matches = [&](std::string_view span) {
                return declaredBytes == span.size() && expect == toHex16(fnv1a64(span.data(), span.size()));
            };
            // New files hash the exact payload bytes in the document. Older files hashed a compact
            // re-dump of the parsed object (pretty-printed whole files, and compact one-line payloads).
            std::string_view raw;
            if (rootPayloadBytes(sourceText, raw) && matches(raw))
                return SaveResult::Ok;
            const std::string compact = dumpJson(*payload, -1);
            if (matches(compact))
                return SaveResult::Ok;
            return SaveResult::ChecksumMismatch;
        }

        // Any failed respawn or rejected component fails the load, so applyText rolls back to its
        // snapshot instead of reporting Ok over a half-applied world.
        SaveResult mutate(World& world, const nlohmann::ordered_json& root)
        {
            uint32_t   spawnFailures     = 0;
            uint32_t   componentFailures = 0;
            LoadedSave loaded;
            const SaveResult structure = readSavedRows(root, loaded);
            if (structure != SaveResult::Ok)
                return structure;
            const std::vector<std::string>&     removed = loaded.removed;
            const std::vector<SavedEntity>&     rows    = loaded.rows;
            const std::unordered_set<uint64_t>& fileIds = loaded.fileIds;

            std::unordered_map<uint64_t, Entity> live;
            {
                std::unordered_map<uint32_t, uint64_t> ignored;
                indexIds(world, ignored, live, true);
            }

            std::vector<Entity> doomed;
            std::unordered_set<uint32_t> doomedIds;
            for (const std::string& hex : removed)
            {
                uint64_t pid = 0;
                fromHex16(hex, pid);
                const auto it = live.find(pid);
                if (it != live.end() && !skipped(host, world, it->second) && doomedIds.insert(it->second.id()).second)
                    doomed.push_back(it->second);
            }
            world.each<PersistentIdComponent>([&](Entity e, PersistentIdComponent& id) {
                if (id.origin != PersistOrigin::Spawned || skipped(host, world, e))
                    return;
                if (!fileIds.contains(static_cast<uint64_t>(id.id)))
                    doomed.push_back(e);
            });
            for (Entity e : doomed)
                destroySaved(host, world, e);

            live.clear();
            {
                std::unordered_map<uint32_t, uint64_t> ignored;
                indexIds(world, ignored, live, true);
            }

            for (const SavedEntity& row : rows)
            {
                if (live.contains(row.pid))
                    continue;
                if (row.archetype.empty())
                {
                    DE_LOG_WARN("Save: missing {} has no archetype", toHex16(row.pid));
                    continue;
                }
                if (row.origin != PersistOrigin::Spawned && !baseline.contains(row.pid))
                {
                    DE_LOG_WARN("Save: missing {} was not in the baseline", toHex16(row.pid));
                    continue;
                }
                if (!host.respawn)
                {
                    DE_LOG_ERROR("Save: respawn missing for {}", toHex16(row.pid));
                    ++spawnFailures;
                    continue;
                }
                Entity spawned = host.respawn(host.user, world, row.archetype, row.pose);
                if (!spawned.valid())
                {
                    DE_LOG_ERROR("Save: respawn failed for {}", toHex16(row.pid));
                    ++spawnFailures;
                    continue;
                }
                // An old save names the entity by the ANSI-path id. If the baseline captured the
                // UTF-8 id for that alias, stamp the UTF-8 id and keep the old id as legacyId so
                // the rest of this document still applies, and the next save is keyed by UTF-8.
                uint64_t           primary = row.pid;
                uint64_t           legacy  = 0;
                if (const auto it = legacyOf.find(row.pid); it != legacyOf.end())
                {
                    primary = it->second;
                    legacy  = row.pid;
                }
                PersistentIdComponent& slot = stampPersistentId(world, spawned, UUID{ primary }, row.origin, row.archetype);
                if (legacy != 0)
                    slot.legacyId = UUID{ legacy };
            }

            live.clear();
            {
                std::unordered_map<uint32_t, uint64_t> ignored;
                indexIds(world, ignored, live, true);
            }
            std::unordered_map<uint64_t, Entity> pidToEntity = live;

            struct ApplyItem
            {
                int                           order = 100;
                const char*                   key   = "";
                Entity                        entity{};
                const nlohmann::ordered_json* obj = nullptr;
                const SaveBinding*            binding = nullptr;
                uint16_t                      version = 1;
                bool                          rejected = false;
            };
            std::vector<ApplyItem> items;
            static std::unordered_set<std::string> warnedKeys;
            for (const SavedEntity& row : rows)
            {
                const auto found = live.find(row.pid);
                if (found == live.end() || !row.components)
                    continue;
                for (auto it = row.components->begin(); it != row.components->end(); ++it)
                {
                    if (!it->is_object())
                        continue;
                    const std::string key = it.key();
                    const SaveBinding* binding = findSaveBinding(key);
                    if (!binding || !binding->fns || !binding->getOrEmplace || !binding->remove)
                    {
                        if (warnedKeys.size() < static_cast<size_t>(kMaxWarnedKeys) && warnedKeys.insert(key).second)
                            DE_LOG_WARN("Save: no binding for {}", key);
                        continue;
                    }
                    int version = binding->fns->version;
                    SaveReader header(*it, nullptr);
                    if (!header.i32("v", version, 0, 65535))
                    {
                        DE_LOG_WARN("Save: {} on {} is invalid", key, toHex16(row.pid));
                        continue;
                    }
                    if (version > binding->fns->version)
                    {
                        DE_LOG_WARN("Save: {} version {} is newer than {}", key, version, binding->fns->version);
                        continue;
                    }
                    ApplyItem item;
                    item.order    = binding->fns->order;
                    item.key      = binding->fns->key;
                    item.entity   = found->second;
                    item.obj      = &(*it);
                    item.binding  = binding;
                    item.version  = static_cast<uint16_t>(version);
                    items.push_back(item);
                }
            }
            std::sort(items.begin(), items.end(), [](const ApplyItem& a, const ApplyItem& b) {
                if (a.order != b.order)
                    return a.order < b.order;
                const int cmp = std::strcmp(a.key, b.key);
                if (cmp != 0)
                    return cmp < 0;
                return a.entity.id() < b.entity.id();
            });

            for (ApplyItem& item : items)
            {
                bool  inserted  = false;
                void* component = item.binding->getOrEmplace(world, item.entity, &inserted);
                if (!component)
                    continue;
                SaveReader in(*item.obj, &pidToEntity);
                item.binding->fns->apply(component, &in, item.version);
                if (!in.failed())
                    continue;
                item.rejected = true;
                ++componentFailures;
                DE_LOG_WARN("Save: {} on {} rejected", item.key, item.entity.id());
                if (inserted)
                    item.binding->remove(world, item.entity);
            }
            for (const ApplyItem& item : items)
            {
                if (item.rejected || !item.binding->fns->bindRefs)
                    continue;
                void* component = item.binding->getOrEmplace(world, item.entity, nullptr);
                if (!component)
                    continue;
                SaveReader in(*item.obj, &pidToEntity);
                item.binding->fns->bindRefs(component, &in);
                if (in.unresolvedRefs() > 0)
                    DE_LOG_WARN("Save: {} has {} unresolved refs", item.key, in.unresolvedRefs());
            }
            if (spawnFailures > 0)
            {
                DE_LOG_ERROR("Save: {} respawns failed", spawnFailures);
                return SaveResult::SpawnFailed;
            }
            if (componentFailures > 0)
            {
                DE_LOG_ERROR("Save: {} components rejected", componentFailures);
                return SaveResult::ComponentInvalid;
            }
            return SaveResult::Ok;
        }

        SaveResult applyText(World& world, std::string_view text, bool rollback)
        {
            nlohmann::ordered_json root;
            SaveResult             error = SaveResult::Ok;
            if (!parseDocument(text, root, error))
                return error;
            const SaveResult envelope = checkEnvelope(root, envelopeContext(), text);
            if (envelope != SaveResult::Ok)
                return envelope;
            return applyChecked(world, root, rollback);
        }

        // root has passed checkEnvelope.
        SaveResult applyChecked(World& world, const nlohmann::ordered_json& root, bool rollback)
        {
            if (rollback)
                return mutate(world, root);

            LoadedSave loaded;
            const SaveResult structure = readSavedRows(root, loaded);
            if (structure != SaveResult::Ok)
                return structure;

            std::string snapshot;
            const SaveResult shot = buildDocument(world, SaveKind::Quick, "snapshot", snapshot);
            if (shot != SaveResult::Ok)
                return shot;
            if (host.beginLoad)
                host.beginLoad(host.user, world);
            const SaveResult mutated = mutate(world, root);
            if (mutated != SaveResult::Ok)
            {
                const SaveResult back = applyText(world, snapshot, true);
                if (back != SaveResult::Ok)
                    DE_LOG_ERROR("Save: rollback failed ({})", toString(back));
                if (host.afterApply)
                    host.afterApply(host.user, world);
                if (host.endLoad)
                    host.endLoad(host.user, world);
                return mutated;
            }
            if (host.afterApply)
                host.afterApply(host.user, world);
            if (host.endLoad)
                host.endLoad(host.user, world);
            return SaveResult::Ok;
        }

        void finishSave(const Job& saved)
        {
            if (saved.kind != SaveKind::Manual)
                trimRing(saved.kind, saved.path);
        }

        enum class UtcPeek
        {
            Ok,
            Unreadable,
            Corrupt
        };

        UtcPeek peekUtc(const std::filesystem::path& path, std::string& out)
        {
            std::string text;
            if (readCapped(path, text, kMaxFileBytes) != SaveResult::Ok)
                return UtcPeek::Unreadable;
            nlohmann::ordered_json root;
            SaveResult             error = SaveResult::Ok;
            if (!parseDocument(text, root, error) || !readText(root, "savedAtUtc", out))
                return UtcPeek::Corrupt;
            return UtcPeek::Ok;
        }

        std::string quarantineNotice;

        void quarantine(const std::filesystem::path& path)
        {
            std::filesystem::path corrupt = path;
            corrupt += L".corrupt";
            std::error_code ec;
            std::filesystem::rename(path, corrupt, ec);
            if (ec)
            {
                // genericUtf8Text: path::string() throws on a non-ACP Windows character, and
                // generic_u8string() on an unpaired UTF-16 surrogate.
                const std::string utf8 = genericUtf8Text(path);
                DE_LOG_ERROR("Save: could not move {} aside ({})", utf8, ec.message());
                return;
            }
            DE_LOG_WARN("Save: moved {} aside (corrupt)", fileNameUtf8(path));
            trimCorruptSaves(kMaxCorruptSaves);
            quarantineNotice = "1 save was moved aside";
        }

        // Names carry the UTC save time (prefix_YYYY-MM-DD_HH-MM-SS_xxxx.json), so name order is
        // age order and no file has to be opened. listSaveFiles returns names sorted.
        void trimRing(SaveKind kind, const std::filesystem::path& keep)
        {
            const int cap = kind == SaveKind::Quick ? kQuickRing : kind == SaveKind::Auto ? kAutoRing : 0;
            if (cap <= 0)
                return;
            const char* prefix = kind == SaveKind::Quick ? "quick_" : "auto_";
            std::vector<SaveFileInfo> files;
            if (listSaveFiles(files) != SaveResult::Ok)
                return;
            std::vector<std::filesystem::path> ring;
            for (const SaveFileInfo& info : files)
            {
                if (info.name.starts_with(prefix))
                    ring.push_back(info.path);
            }
            size_t victim = 0;
            while (ring.size() > static_cast<size_t>(cap) && victim < ring.size())
            {
                if (ring[victim] == keep)
                {
                    ++victim;
                    continue;
                }
                std::error_code ec;
                std::filesystem::remove(ring[victim], ec);
                ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(victim));
            }
        }

        std::filesystem::path makeUniquePath(SaveKind kind, SaveResult& error)
        {
            const auto dir = savesDirectory();
            if (dir.empty())
            {
                error = SaveResult::NoSavesDir;
                return {};
            }
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec))
            {
                error = SaveResult::NoSavesDir;
                return {};
            }
            for (int attempt = 0; attempt < 8; ++attempt)
            {
                std::string name;
                error = makeSaveName(kind, name);
                if (error != SaveResult::Ok)
                    return {};
                const auto path = dir / name;
                if (!std::filesystem::exists(path, ec) && !ec)
                {
                    error = SaveResult::Ok;
                    return path;
                }
            }
            error = SaveResult::IoOpenFailed;
            return {};
        }
    };

    SaveSystem::SaveSystem() :
        m(std::make_unique<Impl>())
    {
    }

    SaveSystem::~SaveSystem() = default;

    void SaveSystem::setHost(const SaveHost& host)
    {
        m->host = host;
    }

    void SaveSystem::setWorldIdentity(const std::filesystem::path& scenePath, std::string hash, std::string procedural)
    {
        m->scenePath   = Dark::sceneContentId(scenePath);
        m->sceneHash   = std::move(hash);
        // Stored as written: the load check and the rollback snapshot compare against the file.
        m->procedural  = utf8AsDumped(procedural);
    }

    void SaveSystem::captureBaseline(World& world)
    {
        m->baseline.clear();
        m->legacyOf.clear();
        world.each<PersistentIdComponent>([&](Entity e, PersistentIdComponent& id) {
            if (id.origin == PersistOrigin::Spawned || static_cast<uint64_t>(id.id) == 0)
                return;
            if (skipped(m->host, world, e))
                return;
            m->baseline.insert(static_cast<uint64_t>(id.id));
        });
        world.each<PersistentIdComponent>([&](Entity e, PersistentIdComponent& id) {
            if (id.origin == PersistOrigin::Spawned || static_cast<uint64_t>(id.id) == 0)
                return;
            if (skipped(m->host, world, e))
                return;
            const uint64_t legacy = static_cast<uint64_t>(id.legacyId);
            if (legacy == 0 || legacy == static_cast<uint64_t>(id.id))
                return;
            // A legacy id that is already some entity's primary stays only a primary: the
            // respawn gate still sees it, but it must not map back to this entity.
            if (!m->baseline.contains(legacy))
                m->legacyOf.emplace(legacy, static_cast<uint64_t>(id.id));
            m->baseline.insert(legacy);
        });
    }

    SaveResult SaveSystem::requestSave(SaveKind kind, std::string_view displayName)
    {
        if (m->inflight)
        {
            if (kind == SaveKind::Auto)
            {
                m->intent.active  = true;
                m->intent.loading = false;
                m->intent.kind    = SaveKind::Auto;
                m->intent.display = trimDisplay(displayName);
                return SaveResult::Ok;
            }
            return SaveResult::Busy;
        }
        if (m->intent.active && !m->intent.waiting && !m->intent.loading)
        {
            if (kind == SaveKind::Auto && m->intent.kind == SaveKind::Auto)
            {
                m->intent.display = trimDisplay(displayName);
                return SaveResult::Ok;
            }
            return SaveResult::Busy;
        }

        SaveResult why = SaveResult::Ok;
        if (!m->allowSave(why))
        {
            if (kind != SaveKind::Auto)
                return why;
            if (!m->intent.waiting)
                m->intent.since = std::chrono::steady_clock::now();
            m->intent.active  = true;
            m->intent.waiting = true;
            m->intent.loading = false;
            m->intent.kind    = SaveKind::Auto;
            m->intent.display = trimDisplay(displayName);
            return SaveResult::Ok;
        }

        m->intent.active  = true;
        m->intent.waiting = false;
        m->intent.loading = false;
        m->intent.kind    = kind;
        m->intent.display = trimDisplay(displayName);
        return SaveResult::Ok;
    }

    SaveResult SaveSystem::requestLoadName(std::string_view fileName)
    {
        if (!validSaveFileName(fileName))
            return SaveResult::PathInvalid;
        if (m->inflight || (m->intent.active && !m->intent.waiting))
            return SaveResult::Busy;
        const SaveResult gate = m->allowLoad();
        if (gate != SaveResult::Ok)
            return gate;
        const auto dir = savesDirectory();
        if (dir.empty())
            return SaveResult::NoSavesDir;
        m->intent.active   = true;
        m->intent.waiting  = false;
        m->intent.loading  = true;
        m->intent.fileName = std::string(fileName);
        return SaveResult::Ok;
    }

    SaveResult SaveSystem::requestLoadNewest(SaveKind kind)
    {
        m->quarantineNotice.clear();
        std::vector<SaveFileInfo> files;
        const SaveResult listed = listSaveFiles(files);
        if (listed != SaveResult::Ok)
            return listed;
        const char* prefix = kind == SaveKind::Quick ? "quick_" : kind == SaveKind::Auto ? "auto_" : "save_";
        // Newest name first (names carry the UTC save time). Only files newer than the first good
        // one are opened: a corrupt one is moved aside, an unreadable one stops the search so an
        // older save is not loaded in place of a newer one that is only locked.
        std::string bestName;
        for (auto it = files.rbegin(); it != files.rend(); ++it)
        {
            const SaveFileInfo& info = *it;
            if (!info.name.starts_with(prefix))
                continue;
            std::string utc;
            const Impl::UtcPeek peek = m->peekUtc(info.path, utc);
            if (peek == Impl::UtcPeek::Unreadable)
                return SaveResult::IoReadFailed;
            if (peek == Impl::UtcPeek::Corrupt)
            {
                m->quarantine(info.path);
                continue;
            }
            bestName = info.name;
            break;
        }
        if (bestName.empty())
            return SaveResult::PathInvalid;
        return requestLoadName(bestName);
    }

    void SaveSystem::service(World& world)
    {
        Impl::Job finished;
        bool      have = false;
        {
            std::lock_guard<std::mutex> lock(m->mu);
            if (m->hasDone)
            {
                finished    = std::move(m->done);
                m->last     = m->doneResult;
                m->hasDone  = false;
                m->inflight = false;
                have        = true;
            }
        }
        if (have)
        {
            if (m->last == SaveResult::Ok && finished.op == Impl::Job::Op::Save)
                m->finishSave(finished);
            else if (finished.op == Impl::Job::Op::Load)
            {
                if (m->last != SaveResult::Ok)
                    DE_LOG_WARN("Save: load failed ({})", toString(m->last));
                else if (world.generation() != finished.worldGen)
                {
                    DE_LOG_WARN("Save: dropped load, the scene changed while it was reading");
                    m->last = SaveResult::SceneMismatch;
                }
                else
                {
                    const SaveResult gate = m->allowLoad();
                    if (gate != SaveResult::Ok)
                        m->last = gate;
                    else
                        m->last = m->applyChecked(world, finished.root, false);
                }
            }
        }

        if (m->inflight || !m->intent.active)
            return;

        if (m->intent.waiting)
        {
            SaveResult why = SaveResult::Ok;
            if (!m->allowSave(why))
            {
                const auto elapsed = std::chrono::steady_clock::now() - m->intent.since;
                if (elapsed > std::chrono::seconds(10))
                {
                    DE_LOG_WARN("Save: skipped autosave ({})", toString(why));
                    m->intent = {};
                    m->last   = why;
                }
                return;
            }
            m->intent.waiting = false;
        }

        if (m->intent.loading)
        {
            const SaveResult gate = m->allowLoad();
            if (gate != SaveResult::Ok)
            {
                m->last   = gate;
                m->intent = {};
                return;
            }
            m->ensureThread();
            {
                std::lock_guard<std::mutex> lock(m->mu);
                m->job.op       = Impl::Job::Op::Load;
                m->job.path     = savesDirectory() / m->intent.fileName;
                m->job.bytes.clear();
                m->job.worldGen = world.generation();
                m->job.envelope = m->envelopeContext();
                m->job.root     = nullptr;
                m->hasJob    = true;
                m->inflight  = true;
            }
            m->intent = {};
            m->cv.notify_one();
            return;
        }

        SaveResult why = SaveResult::Ok;
        if (!m->allowSave(why))
        {
            m->last   = why;
            m->intent = {};
            return;
        }
        std::string json;
        const SaveResult built = m->buildDocument(world, m->intent.kind, m->intent.display, json);
        if (built != SaveResult::Ok)
        {
            m->last   = built;
            m->intent = {};
            return;
        }
        SaveResult pathError = SaveResult::Ok;
        const auto path = m->makeUniquePath(m->intent.kind, pathError);
        if (path.empty())
        {
            m->last   = pathError;
            m->intent = {};
            return;
        }
        m->ensureThread();
        {
            std::lock_guard<std::mutex> lock(m->mu);
            m->job.op    = Impl::Job::Op::Save;
            m->job.path  = path;
            m->job.bytes = std::move(json);
            m->job.kind  = m->intent.kind;
            m->hasJob    = true;
            m->inflight  = true;
        }
        m->intent = {};
        m->cv.notify_one();
    }

    SaveResult SaveSystem::lastResult() const
    {
        return m->last;
    }

    bool SaveSystem::busy() const
    {
        return m->inflight || (m->intent.active && !m->intent.waiting);
    }

    const std::string& SaveSystem::lastQuarantineNotice() const
    {
        return m->quarantineNotice;
    }

    void SaveSystem::clearQuarantineNotice()
    {
        m->quarantineNotice.clear();
    }

    SaveResult SaveSystem::capturePayload(World& world, std::string& jsonOut)
    {
        return m->buildDocument(world, SaveKind::Manual, "", jsonOut);
    }

    SaveResult SaveSystem::applyPayloadText(World& world, std::string_view text)
    {
        const SaveResult result = m->applyText(world, text, false);
        m->last = result;
        return result;
    }

    SaveResult SaveSystem::saveNow(World& world, const std::filesystem::path& path, SaveKind kind, std::string_view displayName)
    {
        const auto name = fileNameUtf8(path);
        if (!validSaveFileName(name))
            return SaveResult::PathInvalid;
        SaveResult why = SaveResult::Ok;
        if (!m->allowSave(why))
            return why;
        std::string json;
        const SaveResult built = m->buildDocument(world, kind, displayName, json);
        if (built != SaveResult::Ok)
            return built;
        const SaveResult wrote = writeAtomic(path, json);
        m->last = wrote;
        if (wrote == SaveResult::Ok && path.parent_path() == savesDirectory())
            m->finishSave(Impl::Job{ Impl::Job::Op::Save, {}, path, kind });
        return wrote;
    }

    SaveResult SaveSystem::loadNow(World& world, const std::filesystem::path& path)
    {
        m->quarantineNotice.clear();
        const auto name = fileNameUtf8(path);
        if (!validSaveFileName(name))
            return SaveResult::PathInvalid;
        const SaveResult gate = m->allowLoad();
        if (gate != SaveResult::Ok)
            return gate;
        std::string text;
        const SaveResult read = readCapped(path, text, kMaxFileBytes);
        if (read != SaveResult::Ok)
        {
            m->last = read;
            return read;
        }
        const SaveResult applied = m->applyText(world, text, false);
        m->last = applied;
        return applied;
    }

} // namespace Dark::Save
