#include "Ui/RmlUiHost.h"

#include "Assets/Image.h"
#include "Core/ContentRoots.h"
#include "Core/Log.h"
#include "Input/Input.h"
#include "Render/EnhancedBarrierEmitter.h"
#include "Render/Profile.h"
#include "Render/Renderer.h"
#include "Render/ShaderCompile.h"
#include "Render/Texture2D.h"

#include <d3d12.h>
#include <wrl/client.h>

#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4201 4244 4267 4458 4701 4702)
#include <RmlUi/Core.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/DataModelHandle.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/SystemInterface.h>
#include <RmlUi/Debugger.h>
#pragma warning(pop)

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace
{

    using Microsoft::WRL::ComPtr;

    constexpr float kStickThreshold = 0.55f;
    constexpr float kNavRepeatDelay = 0.40f;
    constexpr float kNavRepeatRate  = 0.16f;
    // Editors often write a file twice. Wait until the stamp stays still before reloading.
    constexpr double kUiWatchSettleSeconds = 0.25;

    struct UiWatchFile
    {
        std::string                         virtualPath;
        std::filesystem::file_time_type     stamp{};
        std::uintmax_t                      bytes   = 0;
        bool                                seen    = false;
        bool                                pending = false;
        std::filesystem::file_time_type     pendingStamp{};
        std::uintmax_t                      pendingBytes = 0;
        std::chrono::steady_clock::time_point pendingAt{};
    };

    bool equalsIgnoreCase(std::string_view a, std::string_view b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
        {
            unsigned char ca = static_cast<unsigned char>(a[i]);
            unsigned char cb = static_cast<unsigned char>(b[i]);
            if (ca >= 'A' && ca <= 'Z')
                ca = static_cast<unsigned char>(ca - 'A' + 'a');
            if (cb >= 'A' && cb <= 'Z')
                cb = static_cast<unsigned char>(cb - 'A' + 'a');
            if (ca != cb)
                return false;
        }
        return true;
    }

    bool endsWithIgnoreCase(std::string_view value, std::string_view suffix)
    {
        if (value.size() < suffix.size())
            return false;
        return equalsIgnoreCase(value.substr(value.size() - suffix.size()), suffix);
    }

    std::string virtualUiPath(const std::filesystem::path& contentRoot, const std::filesystem::path& file)
    {
        std::error_code ec;
        const std::filesystem::path rel = std::filesystem::relative(file, contentRoot, ec);
        if (ec)
            return {};
        std::string out;
        for (const std::filesystem::path& part : rel)
        {
            const std::string piece = part.string();
            if (piece.empty() || piece == ".")
                continue;
            if (!out.empty())
                out.push_back('/');
            out += piece;
        }
        return out;
    }

    struct GpuVertex
    {
        float x, y;
        float r, g, b, a;
        float u, v;
    };

    static_assert(sizeof(GpuVertex) == 32, "RmlUi vertex stride");

    std::string escapeRml(std::string_view text)
    {
        std::string out;
        out.reserve(text.size());
        for (char c : text)
        {
            switch (c)
            {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            default:
                out.push_back(c);
                break;
            }
        }
        return out;
    }

    std::string normalizeContentPath(const std::string& path)
    {
        std::vector<std::string> parts;
        std::string              current;
        for (size_t i = 0; i <= path.size(); ++i)
        {
            const bool end = i == path.size();
            const char c   = end ? '/' : path[i];
            if (c != '/' && c != '\\')
            {
                current.push_back(c);
                continue;
            }
            if (current.empty() || current == ".")
            {
                current.clear();
                continue;
            }
            if (current == "..")
            {
                if (!parts.empty())
                    parts.pop_back();
            }
            else
                parts.push_back(current);
            current.clear();
        }
        std::string out;
        for (size_t i = 0; i < parts.size(); ++i)
        {
            if (i != 0)
                out.push_back('/');
            out += parts[i];
        }
        return out;
    }

    bool failedHr(HRESULT hr, const char* what)
    {
        if (SUCCEEDED(hr))
            return false;
        DE_LOG_ERROR(Dark::LogCategory::Render, "RmlUi: {} failed (HRESULT 0x{:08X})", what, static_cast<unsigned>(hr));
        return true;
    }

    // GL3 clip mask: color draws test EQUAL. Set/SetInverse replace the stencil ref. Intersect increments.
    D3D12_DEPTH_STENCIL_DESC stencilState(D3D12_COMPARISON_FUNC func, D3D12_STENCIL_OP pass)
    {
        D3D12_DEPTH_STENCIL_DESC desc{};
        desc.DepthEnable                  = FALSE;
        desc.DepthWriteMask               = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.StencilEnable                = TRUE;
        desc.StencilReadMask              = 0xFF;
        desc.StencilWriteMask             = 0xFF;
        desc.FrontFace.StencilFailOp      = D3D12_STENCIL_OP_KEEP;
        desc.FrontFace.StencilDepthFailOp = D3D12_STENCIL_OP_KEEP;
        desc.FrontFace.StencilPassOp      = pass;
        desc.FrontFace.StencilFunc        = func;
        desc.BackFace                     = desc.FrontFace;
        return desc;
    }

    // Wider than one texel when sigma exceeds a single 7-tap pass. Tap i lands at i * step texels.
    void blurKernel(float sigma, float& step, float weights[8])
    {
        step = 1.0f;
        if (sigma > 3.0f)
            step = sigma / 3.0f;
        float norm = 0.0f;
        for (int i = 0; i < 8; ++i)
        {
            const float x = static_cast<float>(i) * step;
            if (sigma < 0.1f)
                weights[i] = (i == 0) ? 1.0f : 0.0f;
            else
                weights[i] = std::exp(-(x * x) / (2.0f * sigma * sigma));
            norm += (i == 0 ? 1.0f : 2.0f) * weights[i];
        }
        if (norm > 0.0f)
        {
            for (int i = 0; i < 8; ++i)
                weights[i] /= norm;
        }
    }

    void setIdentity(float* m)
    {
        std::memset(m, 0, sizeof(float) * 16);
        m[0] = m[5] = m[10] = m[15] = 1.0f;
    }

    void setProjection(float* m, float width, float height)
    {
        std::memset(m, 0, sizeof(float) * 16);
        m[0]  = 2.0f / width;
        m[5]  = -2.0f / height;
        m[10] = 1.0f / 20000.0f;
        m[12] = -1.0f;
        m[13] = 1.0f;
        m[14] = 0.5f;
        m[15] = 1.0f;
    }

    // Column-major: index = column * 4 + row. out = a * b.
    void multiply(const float* a, const float* b, float* out)
    {
        float result[16];
        for (int col = 0; col < 4; ++col)
        {
            for (int row = 0; row < 4; ++row)
            {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k)
                    sum += a[k * 4 + row] * b[col * 4 + k];
                result[col * 4 + row] = sum;
            }
        }
        std::memcpy(out, result, sizeof(result));
    }

    ComPtr<ID3D12Resource> createUpload(ID3D12Device* device, const void* data, UINT size, const char* what)
    {
        ComPtr<ID3D12Resource> resource;
        if (!device || !data || size == 0)
            return resource;

        D3D12_HEAP_PROPERTIES heap{};
        heap.Type                 = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width            = size;
        desc.Height           = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels        = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        if (failedHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&resource)), what))
        {
            resource.Reset();
            return resource;
        }

        void* mapped = nullptr;
        if (failedHr(resource->Map(0, nullptr, &mapped), what) || !mapped)
        {
            resource.Reset();
            return resource;
        }
        std::memcpy(mapped, data, size);
        resource->Unmap(0, nullptr);
        return resource;
    }

    bool isAbsolutePath(const std::string& path)
    {
        if (path.empty())
            return false;
        if (path[0] == '/' || path[0] == '\\')
            return true;
        if (path.size() < 3)
            return false;
        const unsigned char c = static_cast<unsigned char>(path[0]);
        const bool          letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        return letter && path[1] == ':' && (path[2] == '/' || path[2] == '\\');
    }

    std::filesystem::path resolveContentFile(const std::string& path)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path  asGiven(path);
        if (asGiven.is_absolute() && fs::is_regular_file(asGiven, ec))
            return asGiven;
        for (const fs::path& root : Dark::contentRootCandidates())
        {
            const fs::path candidate = root / asGiven;
            if (fs::is_regular_file(candidate, ec))
                return candidate;
        }
        return {};
    }

    // Prefer the authoring content tree. The exe-adjacent copy is replaced on every build,
    // so a save in the source tree is the file this host should read.
    std::filesystem::path resolveRmlContentFile(const std::string& path)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path  asGiven(path);
        if (asGiven.is_absolute() && fs::is_regular_file(asGiven, ec) && !ec)
            return asGiven;
        const fs::path authoring = Dark::authoringContentRoot();
        if (!authoring.empty())
        {
            const fs::path candidate = authoring / asGiven;
            if (fs::is_regular_file(candidate, ec) && !ec)
                return candidate;
        }
        return resolveContentFile(path);
    }

    bool premultiplyStraight(const Dark::Image& image, std::vector<uint8_t>& out)
    {
        if (image.format() != Dark::ImageFormat::RGBA8 || !image.pixels() || image.width() == 0 || image.height() == 0)
            return false;
        const uint32_t w        = image.width();
        const uint32_t h        = image.height();
        const uint32_t srcPitch = image.rowPitchBytes();
        if (srcPitch < w * 4u)
            return false;
        out.resize(static_cast<size_t>(w) * h * 4u);
        const uint8_t* src = image.pixels();
        uint8_t*       dst = out.data();
        for (uint32_t y = 0; y < h; ++y)
        {
            const uint8_t* row = src + static_cast<size_t>(y) * srcPitch;
            for (uint32_t x = 0; x < w; ++x)
            {
                const uint8_t* p = row + static_cast<size_t>(x) * 4u;
                const unsigned a = p[3];
                dst[0]           = static_cast<uint8_t>((p[0] * a) / 255u);
                dst[1]           = static_cast<uint8_t>((p[1] * a) / 255u);
                dst[2]           = static_cast<uint8_t>((p[2] * a) / 255u);
                dst[3]           = p[3];
                dst += 4;
            }
        }
        return true;
    }

    int keyModifiers(const Dark::Input& input)
    {
        int mods = 0;
        if (input.keyDown(Dark::Key::LeftControl) || input.keyDown(Dark::Key::RightControl))
            mods |= Rml::Input::KM_CTRL;
        if (input.keyDown(Dark::Key::LeftShift) || input.keyDown(Dark::Key::RightShift))
            mods |= Rml::Input::KM_SHIFT;
        if (input.keyDown(Dark::Key::LeftAlt) || input.keyDown(Dark::Key::RightAlt))
            mods |= Rml::Input::KM_ALT;
        return mods;
    }

    Rml::Input::KeyIdentifier keyIdentifier(Dark::Key key)
    {
        const auto vk = static_cast<uint16_t>(key);
        if (vk >= static_cast<uint16_t>('A') && vk <= static_cast<uint16_t>('Z'))
            return static_cast<Rml::Input::KeyIdentifier>(Rml::Input::KI_A + (vk - static_cast<uint16_t>('A')));
        if (vk >= static_cast<uint16_t>('0') && vk <= static_cast<uint16_t>('9'))
            return static_cast<Rml::Input::KeyIdentifier>(Rml::Input::KI_0 + (vk - static_cast<uint16_t>('0')));
        switch (key)
        {
        case Dark::Key::Tab:       return Rml::Input::KI_TAB;
        case Dark::Key::Enter:     return Rml::Input::KI_RETURN;
        case Dark::Key::Space:     return Rml::Input::KI_SPACE;
        case Dark::Key::Backspace: return Rml::Input::KI_BACK;
        case Dark::Key::Delete:    return Rml::Input::KI_DELETE;
        case Dark::Key::Left:      return Rml::Input::KI_LEFT;
        case Dark::Key::Up:        return Rml::Input::KI_UP;
        case Dark::Key::Right:     return Rml::Input::KI_RIGHT;
        case Dark::Key::Down:      return Rml::Input::KI_DOWN;
        case Dark::Key::Escape:    return Rml::Input::KI_ESCAPE;
        default:                   return Rml::Input::KI_UNKNOWN;
        }
    }

    Rml::Input::KeyIdentifier desiredDirection(const Dark::Input& input)
    {
        if (input.buttonDown(Dark::GamepadButton::DPadLeft))
            return Rml::Input::KI_LEFT;
        if (input.buttonDown(Dark::GamepadButton::DPadRight))
            return Rml::Input::KI_RIGHT;
        if (input.buttonDown(Dark::GamepadButton::DPadUp))
            return Rml::Input::KI_UP;
        if (input.buttonDown(Dark::GamepadButton::DPadDown))
            return Rml::Input::KI_DOWN;

        const float x  = input.axis(Dark::GamepadAxis::LeftX);
        const float y  = input.axis(Dark::GamepadAxis::LeftY);
        const float ax = x < 0.0f ? -x : x;
        const float ay = y < 0.0f ? -y : y;
        if (ax < kStickThreshold && ay < kStickThreshold)
            return Rml::Input::KI_UNKNOWN;
        if (ax >= ay)
            return x > 0.0f ? Rml::Input::KI_RIGHT : Rml::Input::KI_LEFT;
        // XInput Y is up-positive.
        return y > 0.0f ? Rml::Input::KI_UP : Rml::Input::KI_DOWN;
    }

    Rml::Input::KeyIdentifier menuDirection(const Dark::Input& input)
    {
        if (input.keyDown(Dark::Key::Left))
            return Rml::Input::KI_LEFT;
        if (input.keyDown(Dark::Key::Right))
            return Rml::Input::KI_RIGHT;
        if (input.keyDown(Dark::Key::Up) || input.keyDown(Dark::Key::W))
            return Rml::Input::KI_UP;
        if (input.keyDown(Dark::Key::Down) || input.keyDown(Dark::Key::S))
            return Rml::Input::KI_DOWN;
        return desiredDirection(input);
    }

    // Pause keeps W, S, the stick, and left/right for the fly camera. Arrows and the D-pad only.
    Rml::Input::KeyIdentifier pauseDirection(const Dark::Input& input)
    {
        if (input.keyDown(Dark::Key::Up))
            return Rml::Input::KI_UP;
        if (input.keyDown(Dark::Key::Down))
            return Rml::Input::KI_DOWN;
        if (input.buttonDown(Dark::GamepadButton::DPadUp))
            return Rml::Input::KI_UP;
        if (input.buttonDown(Dark::GamepadButton::DPadDown))
            return Rml::Input::KI_DOWN;
        return Rml::Input::KI_UNKNOWN;
    }

    struct DirectionRepeat
    {
        Rml::Input::KeyIdentifier key  = Rml::Input::KI_UNKNOWN;
        float                     held = 0.0f;
        float                     next = 0.0f;

        void clear(Rml::Context* context, int mods)
        {
            if (context && key != Rml::Input::KI_UNKNOWN)
                context->ProcessKeyUp(key, mods);
            key  = Rml::Input::KI_UNKNOWN;
            held = 0.0f;
            next = 0.0f;
        }

        void tick(Rml::Context* context, int mods, Rml::Input::KeyIdentifier desired, float dt)
        {
            if (!context)
                return;
            if (desired == Rml::Input::KI_UNKNOWN)
            {
                clear(context, mods);
                return;
            }
            if (desired != key)
            {
                if (key != Rml::Input::KI_UNKNOWN)
                    context->ProcessKeyUp(key, mods);
                key  = desired;
                held = 0.0f;
                next = kNavRepeatDelay;
                context->ProcessKeyDown(key, mods);
                return;
            }
            held += dt;
            while (held >= next)
            {
                context->ProcessKeyDown(key, mods);
                next += kNavRepeatRate;
            }
        }
    };

    // One axis of the settings page. Unlike DirectionRepeat, this does not feed keys to Rml.
    // Left and right step the volume slider by 5. Up and down scroll a list.
    struct AxisRepeat
    {
        int   dir  = 0;
        float held = 0.0f;
        float next = 0.0f;

        void clear()
        {
            dir  = 0;
            held = 0.0f;
            next = 0.0f;
        }

        bool fire(int desired, float dt)
        {
            if (desired == 0)
            {
                clear();
                return false;
            }
            if (desired != dir)
            {
                dir  = desired;
                held = 0.0f;
                next = kNavRepeatDelay;
                return true;
            }
            held += dt;
            if (held < next)
                return false;
            next += kNavRepeatRate;
            return true;
        }
    };

    struct GeoSlot
    {
        bool                   live = false;
        ComPtr<ID3D12Resource> vb;
        ComPtr<ID3D12Resource> ib;
        UINT                   indexCount = 0;
    };

    struct TexSlot
    {
        bool                             live  = false;
        float                            flipV = 0.0f;
        Dark::Texture2D                  texture;
        ComPtr<ID3D12Resource>           copy;
        ComPtr<ID3D12DescriptorHeap>     srvHeap;
        D3D12_GPU_DESCRIPTOR_HANDLE      srv{};
    };

    // Matches cbuffer RmlGradient (b1) in content/shaders/RmlUi.hlsl. The upload is 256 bytes.
    struct GradientCb
    {
        float meta[4];
        float vector[4];
        float pos0[4];
        float pos1[4];
        float color[8][4];
    };
    static_assert(sizeof(GradientCb) == 192, "Rml gradient constant buffer");

    struct ShaderSlot
    {
        bool                   live = false;
        ComPtr<ID3D12Resource> cb;
    };

    // Column-major, matching Rml::Matrix4f and HLSL mul(matrix, color). The constant column is scaled by alpha.
    bool makeColorMatrix(const Rml::String& name, const Rml::Dictionary& parameters, float out[16])
    {
        Rml::Matrix4f matrix = Rml::Matrix4f::Identity();
        if (name == "brightness")
        {
            const float value = Rml::Get(parameters, "value", 1.0f);
            matrix            = Rml::Matrix4f::Diag(value, value, value, 1.0f);
        }
        else if (name == "contrast")
        {
            const float value    = Rml::Get(parameters, "value", 1.0f);
            const float grayness = 0.5f - 0.5f * value;
            matrix               = Rml::Matrix4f::Diag(value, value, value, 1.0f);
            matrix.SetColumn(3, Rml::Vector4f(grayness, grayness, grayness, 1.0f));
        }
        else if (name == "invert")
        {
            const float value    = Rml::Math::Clamp(Rml::Get(parameters, "value", 1.0f), 0.0f, 1.0f);
            const float inverted = 1.0f - 2.0f * value;
            matrix               = Rml::Matrix4f::Diag(inverted, inverted, inverted, 1.0f);
            matrix.SetColumn(3, Rml::Vector4f(value, value, value, 1.0f));
        }
        else if (name == "grayscale")
        {
            const float value     = Rml::Get(parameters, "value", 1.0f);
            const float rev       = 1.0f - value;
            const Rml::Vector3f g = value * Rml::Vector3f(0.2126f, 0.7152f, 0.0722f);
            matrix                = Rml::Matrix4f::FromRows({ g.x + rev, g.y, g.z, 0.0f }, { g.x, g.y + rev, g.z, 0.0f }, { g.x, g.y, g.z + rev, 0.0f },
                { 0.0f, 0.0f, 0.0f, 1.0f });
        }
        else if (name == "sepia")
        {
            const float value       = Rml::Get(parameters, "value", 1.0f);
            const float rev         = 1.0f - value;
            const Rml::Vector3f rMix = value * Rml::Vector3f(0.393f, 0.769f, 0.189f);
            const Rml::Vector3f gMix = value * Rml::Vector3f(0.349f, 0.686f, 0.168f);
            const Rml::Vector3f bMix = value * Rml::Vector3f(0.272f, 0.534f, 0.131f);
            matrix = Rml::Matrix4f::FromRows({ rMix.x + rev, rMix.y, rMix.z, 0.0f }, { gMix.x, gMix.y + rev, gMix.z, 0.0f },
                { bMix.x, bMix.y, bMix.z + rev, 0.0f }, { 0.0f, 0.0f, 0.0f, 1.0f });
        }
        else if (name == "hue-rotate")
        {
            const float value = Rml::Get(parameters, "value", 1.0f);
            const float s     = Rml::Math::Sin(value);
            const float c     = Rml::Math::Cos(value);
            matrix            = Rml::Matrix4f::FromRows(
                { 0.213f + 0.787f * c - 0.213f * s, 0.715f - 0.715f * c - 0.715f * s, 0.072f - 0.072f * c + 0.928f * s, 0.0f },
                { 0.213f - 0.213f * c + 0.143f * s, 0.715f + 0.285f * c + 0.140f * s, 0.072f - 0.072f * c - 0.283f * s, 0.0f },
                { 0.213f - 0.213f * c - 0.787f * s, 0.715f - 0.715f * c + 0.715f * s, 0.072f + 0.928f * c + 0.072f * s, 0.0f },
                { 0.0f, 0.0f, 0.0f, 1.0f });
        }
        else if (name == "saturate")
        {
            const float value = Rml::Get(parameters, "value", 1.0f);
            matrix            = Rml::Matrix4f::FromRows(
                { 0.213f + 0.787f * value, 0.715f - 0.715f * value, 0.072f - 0.072f * value, 0.0f },
                { 0.213f - 0.213f * value, 0.715f + 0.285f * value, 0.072f - 0.072f * value, 0.0f },
                { 0.213f - 0.213f * value, 0.715f - 0.715f * value, 0.072f + 0.928f * value, 0.0f }, { 0.0f, 0.0f, 0.0f, 1.0f });
        }
        else
            return false;

        static_assert(sizeof(Rml::Matrix4f) == sizeof(float) * 16, "Rml color matrix");
        std::memcpy(out, matrix.data(), sizeof(float) * 16);
        return true;
    }

    class RmlRender final : public Rml::RenderInterface
    {
    public:
        void setRenderer(Dark::Renderer* renderer) { m_renderer = renderer; }

        bool createPipeline(Dark::Renderer& renderer)
        {
            releaseGpu(renderer);
            ID3D12Device* device = renderer.device();
            if (!device)
            {
                DE_LOG_ERROR(Dark::LogCategory::Render, "RmlUi: renderer has no device");
                return false;
            }

            D3D12_DESCRIPTOR_RANGE srvRanges[2]{};
            srvRanges[0].RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            srvRanges[0].NumDescriptors                    = 1;
            srvRanges[0].BaseShaderRegister                = 0;
            srvRanges[0].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
            srvRanges[1]                                   = srvRanges[0];
            srvRanges[1].BaseShaderRegister                = 1;

            D3D12_ROOT_PARAMETER params[4]{};
            params[0].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            params[0].ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;
            params[0].Constants.ShaderRegister = 0;
            params[0].Constants.Num32BitValues = 32;

            params[1].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[1].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;
            params[1].DescriptorTable.NumDescriptorRanges = 1;
            params[1].DescriptorTable.pDescriptorRanges   = &srvRanges[0];

            params[2].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
            params[2].ShaderVisibility          = D3D12_SHADER_VISIBILITY_PIXEL;
            params[2].Descriptor.ShaderRegister = 1;

            // t1 is the mask-image coverage texture. Shaders that do not sample it leave this table unset.
            params[3].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[3].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;
            params[3].DescriptorTable.NumDescriptorRanges = 1;
            params[3].DescriptorTable.pDescriptorRanges   = &srvRanges[1];

            D3D12_STATIC_SAMPLER_DESC samp{};
            samp.Filter           = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            samp.AddressU         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            samp.AddressV         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            samp.AddressW         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            samp.MaxLOD           = D3D12_FLOAT32_MAX;
            samp.ShaderRegister   = 0;
            samp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

            D3D12_ROOT_SIGNATURE_DESC rsDesc{};
            rsDesc.NumParameters     = 4;
            rsDesc.pParameters       = params;
            rsDesc.NumStaticSamplers = 1;
            rsDesc.pStaticSamplers   = &samp;
            rsDesc.Flags             = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

            ComPtr<ID3DBlob> rsBlob;
            ComPtr<ID3DBlob> rsErr;
            if (failedHr(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr), "D3D12SerializeRootSignature"))
            {
                if (rsErr)
                    DE_LOG_ERROR(Dark::LogCategory::Render, "RmlUi root signature: {}", static_cast<const char*>(rsErr->GetBufferPointer()));
                return false;
            }
            if (failedHr(device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&m_root)), "CreateRootSignature"))
                return false;

            ComPtr<ID3DBlob> vs;
            ComPtr<ID3DBlob> ps;
            if (!Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "VSMain", Dark::ShaderStage::Vertex, vs)
                || !Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSMain", Dark::ShaderStage::Pixel, ps))
            {
                m_root.Reset();
                return false;
            }

            D3D12_INPUT_ELEMENT_DESC layout[3]{};
            layout[0].SemanticName      = "POSITION";
            layout[0].Format            = DXGI_FORMAT_R32G32_FLOAT;
            layout[0].InputSlotClass    = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
            layout[1].SemanticName      = "COLOR";
            layout[1].Format            = DXGI_FORMAT_R32G32B32A32_FLOAT;
            layout[1].AlignedByteOffset = 8;
            layout[1].InputSlotClass    = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
            layout[2].SemanticName      = "TEXCOORD";
            layout[2].Format            = DXGI_FORMAT_R32G32_FLOAT;
            layout[2].AlignedByteOffset = 24;
            layout[2].InputSlotClass    = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;

            D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
            pso.pRootSignature                        = m_root.Get();
            pso.VS                                    = { vs->GetBufferPointer(), vs->GetBufferSize() };
            pso.PS                                    = { ps->GetBufferPointer(), ps->GetBufferSize() };
            pso.SampleMask                            = UINT_MAX;
            pso.BlendState.RenderTarget[0].BlendEnable           = TRUE;
            pso.BlendState.RenderTarget[0].SrcBlend              = D3D12_BLEND_ONE;
            pso.BlendState.RenderTarget[0].DestBlend             = D3D12_BLEND_INV_SRC_ALPHA;
            pso.BlendState.RenderTarget[0].BlendOp               = D3D12_BLEND_OP_ADD;
            pso.BlendState.RenderTarget[0].SrcBlendAlpha         = D3D12_BLEND_ONE;
            pso.BlendState.RenderTarget[0].DestBlendAlpha        = D3D12_BLEND_INV_SRC_ALPHA;
            pso.BlendState.RenderTarget[0].BlendOpAlpha          = D3D12_BLEND_OP_ADD;
            pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            pso.RasterizerState.FillMode              = D3D12_FILL_MODE_SOLID;
            pso.RasterizerState.CullMode              = D3D12_CULL_MODE_NONE;
            pso.RasterizerState.DepthClipEnable       = TRUE;
            pso.DepthStencilState.DepthEnable         = FALSE;
            pso.DepthStencilState.DepthWriteMask      = D3D12_DEPTH_WRITE_MASK_ZERO;
            pso.InputLayout                           = { layout, 3 };
            pso.PrimitiveTopologyType                 = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pso.NumRenderTargets                      = 1;
            pso.RTVFormats[0]                         = DXGI_FORMAT_R8G8B8A8_UNORM;
            pso.DSVFormat                             = DXGI_FORMAT_UNKNOWN;
            pso.SampleDesc                            = { 1, 0 };

            if (failedHr(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_pso)), "CreateGraphicsPipelineState"))
            {
                m_root.Reset();
                return false;
            }
            m_root->SetName(L"DE.RmlUiRoot");
            m_pso->SetName(L"DE.RmlUiPso");

            const D3D12_DEPTH_STENCIL_DESC depthEqual   = stencilState(D3D12_COMPARISON_FUNC_EQUAL, D3D12_STENCIL_OP_KEEP);
            const D3D12_DEPTH_STENCIL_DESC depthReplace = stencilState(D3D12_COMPARISON_FUNC_ALWAYS, D3D12_STENCIL_OP_REPLACE);
            const D3D12_DEPTH_STENCIL_DESC depthIncr    = stencilState(D3D12_COMPARISON_FUNC_ALWAYS, D3D12_STENCIL_OP_INCR_SAT);
            const bool                     clipOk      = createExtraPso(device, vs.Get(), ps.Get(), layout, static_cast<UINT8>(D3D12_COLOR_WRITE_ENABLE_ALL), depthEqual, m_psoClip, L"DE.RmlUiPsoClip")
                && createExtraPso(device, vs.Get(), ps.Get(), layout, 0, depthReplace, m_psoMaskReplace, L"DE.RmlUiPsoMaskReplace")
                && createExtraPso(device, vs.Get(), ps.Get(), layout, 0, depthIncr, m_psoMaskIncr, L"DE.RmlUiPsoMaskIncr");
            if (!clipOk)
            {
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi clip mask pipeline failed");
                renderer.deferRelease(m_psoClip.Get());
                renderer.deferRelease(m_psoMaskReplace.Get());
                renderer.deferRelease(m_psoMaskIncr.Get());
                m_psoClip.Reset();
                m_psoMaskReplace.Reset();
                m_psoMaskIncr.Reset();
            }
            else
                DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi clip mask ready");

            ComPtr<ID3DBlob> vsFull;
            ComPtr<ID3DBlob> psCopy;
            ComPtr<ID3DBlob> psBlur;
            if (!Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "VSFull", Dark::ShaderStage::Vertex, vsFull)
                || !Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSCopy", Dark::ShaderStage::Pixel, psCopy)
                || !Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSBlur", Dark::ShaderStage::Pixel, psBlur))
            {
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi layers shaders failed");
            }
            else
            {
                const bool layersOk = createFullPso(device, vsFull.Get(), psCopy.Get(), true, false, m_psoFullComposite, L"DE.RmlUiPsoLayer")
                    && createFullPso(device, vsFull.Get(), psCopy.Get(), false, false, m_psoFullCopy, L"DE.RmlUiPsoLayerCopy")
                    && createFullPso(device, vsFull.Get(), psBlur.Get(), false, false, m_psoFullBlur, L"DE.RmlUiPsoLayerBlur")
                    && createFullPso(device, vsFull.Get(), psCopy.Get(), true, true, m_psoFullCompositeClip, L"DE.RmlUiPsoLayerClip");
                if (!layersOk)
                {
                    DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi layers pipeline failed");
                    renderer.deferRelease(m_psoFullComposite.Get());
                    renderer.deferRelease(m_psoFullCopy.Get());
                    renderer.deferRelease(m_psoFullBlur.Get());
                    renderer.deferRelease(m_psoFullCompositeClip.Get());
                    m_psoFullComposite.Reset();
                    m_psoFullCopy.Reset();
                    m_psoFullBlur.Reset();
                    m_psoFullCompositeClip.Reset();
                }
                else
                {
                    DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi layers ready");
                    ComPtr<ID3DBlob> psMask;
                    if (!Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSMask", Dark::ShaderStage::Pixel, psMask)
                        || !createFullPso(device, vsFull.Get(), psMask.Get(), false, false, m_psoFullMask, L"DE.RmlUiPsoMaskImage"))
                    {
                        DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi mask image pipeline failed");
                        renderer.deferRelease(m_psoFullMask.Get());
                        m_psoFullMask.Reset();
                    }
                    else
                        DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi mask image ready");

                    ComPtr<ID3DBlob> psColor;
                    if (!Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSColor", Dark::ShaderStage::Pixel, psColor)
                        || !createFullPso(device, vsFull.Get(), psColor.Get(), false, false, m_psoFullColor, L"DE.RmlUiPsoColor"))
                    {
                        DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi color matrix pipeline failed");
                        renderer.deferRelease(m_psoFullColor.Get());
                        m_psoFullColor.Reset();
                    }
                    else
                        DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi color matrix ready");

                    ComPtr<ID3DBlob> psDrop;
                    if (!Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSDrop", Dark::ShaderStage::Pixel, psDrop)
                        || !createFullPso(device, vsFull.Get(), psDrop.Get(), false, false, m_psoFullDrop, L"DE.RmlUiPsoDrop"))
                    {
                        DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi drop shadow pipeline failed");
                        renderer.deferRelease(m_psoFullDrop.Get());
                        m_psoFullDrop.Reset();
                    }
                    else
                        DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi drop shadow ready");
                }
            }

            ComPtr<ID3DBlob> psGradient;
            if (!Dark::compileShaderFromContent("shaders/RmlUi.hlsl", "PSGradient", Dark::ShaderStage::Pixel, psGradient))
            {
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi gradient shaders failed");
            }
            else
            {
                D3D12_GRAPHICS_PIPELINE_STATE_DESC gradient = pso;
                gradient.PS                                = { psGradient->GetBufferPointer(), psGradient->GetBufferSize() };
                gradient.DSVFormat                         = DXGI_FORMAT_UNKNOWN;
                bool gradientOk = !failedHr(device->CreateGraphicsPipelineState(&gradient, IID_PPV_ARGS(&m_psoGradient)), "RmlUi gradient PSO");
                if (gradientOk)
                {
                    m_psoGradient->SetName(L"DE.RmlUiPsoGradient");
                    gradient.DepthStencilState = depthEqual;
                    gradient.DSVFormat         = DXGI_FORMAT_D24_UNORM_S8_UINT;
                    gradientOk = !failedHr(device->CreateGraphicsPipelineState(&gradient, IID_PPV_ARGS(&m_psoGradientClip)), "RmlUi gradient clip PSO");
                    if (gradientOk)
                        m_psoGradientClip->SetName(L"DE.RmlUiPsoGradientClip");
                }
                if (!gradientOk)
                {
                    DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi gradient pipeline failed");
                    renderer.deferRelease(m_psoGradient.Get());
                    renderer.deferRelease(m_psoGradientClip.Get());
                    m_psoGradient.Reset();
                    m_psoGradientClip.Reset();
                }
                else
                    DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi gradient ready");
            }

            if (!m_white.createSolidColor(renderer, 255, 255, 255, 255, Dark::Color::TextureUsage::Font))
            {
                DE_LOG_ERROR(Dark::LogCategory::Render, "RmlUi: white texture failed");
                releaseGpu(renderer);
                return false;
            }
            setIdentity(m_transform);
            DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi pipeline ready");
            return true;
        }

        void releaseGpu(Dark::Renderer& renderer)
        {
            for (GeoSlot& slot : m_geometry)
                releaseGeo(renderer, slot);
            for (TexSlot& slot : m_textures)
                releaseTex(renderer, slot);
            for (ShaderSlot& slot : m_shaders)
                releaseShaderSlot(renderer, slot);
            m_geometry.clear();
            m_textures.clear();
            m_shaders.clear();
            if (m_white.valid())
                m_white.deferRelease(renderer);
            renderer.deferRelease(m_pso.Get());
            renderer.deferRelease(m_psoClip.Get());
            renderer.deferRelease(m_psoMaskReplace.Get());
            renderer.deferRelease(m_psoMaskIncr.Get());
            renderer.deferRelease(m_psoFullComposite.Get());
            renderer.deferRelease(m_psoFullCopy.Get());
            renderer.deferRelease(m_psoFullBlur.Get());
            renderer.deferRelease(m_psoFullCompositeClip.Get());
            renderer.deferRelease(m_psoFullMask.Get());
            renderer.deferRelease(m_psoFullColor.Get());
            renderer.deferRelease(m_psoFullDrop.Get());
            renderer.deferRelease(m_psoGradient.Get());
            renderer.deferRelease(m_psoGradientClip.Get());
            renderer.deferRelease(m_stencil.Get());
            releaseLayerTextures(renderer);
            renderer.deferRelease(m_root.Get());
            m_pso.Reset();
            m_psoClip.Reset();
            m_psoMaskReplace.Reset();
            m_psoMaskIncr.Reset();
            m_psoFullComposite.Reset();
            m_psoFullCopy.Reset();
            m_psoFullBlur.Reset();
            m_psoFullCompositeClip.Reset();
            m_psoFullMask.Reset();
            m_psoFullColor.Reset();
            m_psoFullDrop.Reset();
            m_psoGradient.Reset();
            m_psoGradientClip.Reset();
            m_stencil.Reset();
            m_dsvHeap.Reset();
            m_dsvCpu       = {};
            m_stencilW     = 0;
            m_stencilH     = 0;
            m_stencilFailW = 0;
            m_stencilFailH = 0;
            m_clipOn       = false;
            m_maskDraw     = MaskDraw::None;
            m_layerCount   = 0;
            m_root.Reset();
        }

        void begin(Dark::Renderer& renderer)
        {
            m_renderer = &renderer;
            m_cmd      = renderer.commandList();
            m_viewW    = renderer.width() > 0 ? static_cast<int>(renderer.width()) : 1;
            m_viewH    = renderer.height() > 0 ? static_cast<int>(renderer.height()) : 1;
            setProjection(m_projection, static_cast<float>(m_viewW), static_cast<float>(m_viewH));
            m_scissorEnabled = false;
            m_clipOn         = false;
            m_maskDraw       = MaskDraw::None;
            m_stencilRef     = 0;
            m_maskWriteRef   = 0;
            m_layerCount     = 0;
            if (!m_cmd)
                return;
            renderer.bindBackBuffer();
            const D3D12_VIEWPORT viewport = renderer.viewport();
            m_cmd->RSSetViewports(1, &viewport);
            applyScissor();
        }

        void end()
        {
            m_clipOn         = false;
            m_maskDraw       = MaskDraw::None;
            m_layerCount     = 0;
            m_scissorEnabled = false;
            applyScissor();
            if (m_renderer)
                m_renderer->bindBackBuffer();
            m_cmd = nullptr;
        }

        Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices) override
        {
            if (!m_renderer || !m_renderer->device() || vertices.size() == 0 || indices.size() == 0)
                return 0;

            std::vector<GpuVertex> gpu(vertices.size());
            constexpr float        scale = 1.0f / 255.0f;
            for (size_t i = 0; i < vertices.size(); ++i)
            {
                const Rml::Vertex& src = vertices[i];
                GpuVertex&         dst = gpu[i];
                dst.x                  = src.position.x;
                dst.y                  = src.position.y;
                dst.r                  = static_cast<float>(src.colour.red) * scale;
                dst.g                  = static_cast<float>(src.colour.green) * scale;
                dst.b                  = static_cast<float>(src.colour.blue) * scale;
                dst.a                  = static_cast<float>(src.colour.alpha) * scale;
                dst.u                  = src.tex_coord.x;
                dst.v                  = src.tex_coord.y;
            }
            std::vector<uint32_t> index32(indices.size());
            for (size_t i = 0; i < indices.size(); ++i)
                index32[i] = static_cast<uint32_t>(indices[i]);

            ComPtr<ID3D12Resource> vb = createUpload(m_renderer->device(), gpu.data(), static_cast<UINT>(gpu.size() * sizeof(GpuVertex)), "vertex buffer");
            ComPtr<ID3D12Resource> ib = createUpload(m_renderer->device(), index32.data(), static_cast<UINT>(index32.size() * sizeof(uint32_t)), "index buffer");
            if (!vb || !ib)
                return 0;

            const Rml::CompiledGeometryHandle handle = allocGeo();
            GeoSlot&                          slot   = m_geometry[static_cast<size_t>(handle - 1)];
            slot.vb                                  = std::move(vb);
            slot.ib                                  = std::move(ib);
            slot.indexCount                          = static_cast<UINT>(index32.size());
            return handle;
        }

        void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle texture) override
        {
            if (!m_cmd || !m_pso || !m_root || geometry == 0 || geometry > m_geometry.size())
                return;
            GeoSlot& slot = m_geometry[static_cast<size_t>(geometry - 1)];
            if (!slot.live || !slot.vb || !slot.ib || slot.indexCount == 0)
                return;

            float flipV = 0.0f;
            const Dark::Texture2D* sampled = &m_white;
            ID3D12DescriptorHeap* copyHeap = nullptr;
            D3D12_GPU_DESCRIPTOR_HANDLE copySrv{};
            if (texture != 0 && texture <= m_textures.size())
            {
                TexSlot& tex = m_textures[static_cast<size_t>(texture - 1)];
                if (tex.live && tex.copy && tex.srvHeap)
                {
                    copyHeap = tex.srvHeap.Get();
                    copySrv  = tex.srv;
                    flipV    = tex.flipV;
                }
                else if (tex.live && tex.texture.valid())
                {
                    sampled = &tex.texture;
                    flipV   = tex.flipV;
                }
            }
            if (!copyHeap && !sampled->valid())
                return;

            float translate[16];
            setIdentity(translate);
            translate[12] = translation.x;
            translate[13] = translation.y;
            float world[16];
            multiply(m_transform, translate, world);
            float finalM[16];
            multiply(m_projection, world, finalM);

            float constants[17];
            std::memcpy(constants, finalM, sizeof(finalM));
            constants[16] = flipV;

            ID3D12PipelineState* pso = m_pso.Get();
            if (m_maskDraw == MaskDraw::Replace)
                pso = m_psoMaskReplace.Get();
            else if (m_maskDraw == MaskDraw::Increment)
                pso = m_psoMaskIncr.Get();
            else if (m_clipOn)
                pso = m_psoClip.Get();
            if (!pso)
                return;

            m_cmd->SetGraphicsRootSignature(m_root.Get());
            m_cmd->SetPipelineState(pso);
            if (m_clipOn || m_maskDraw != MaskDraw::None)
                m_cmd->OMSetStencilRef(m_maskDraw == MaskDraw::None ? m_stencilRef : m_maskWriteRef);
            m_cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            m_cmd->SetGraphicsRoot32BitConstants(0, 17, constants, 0);
            if (copyHeap)
            {
                ID3D12DescriptorHeap* heaps[] = { copyHeap };
                m_cmd->SetDescriptorHeaps(1, heaps);
                m_cmd->SetGraphicsRootDescriptorTable(1, copySrv);
            }
            else
                sampled->bind(m_cmd, 1);

            D3D12_VERTEX_BUFFER_VIEW vbv{};
            vbv.BufferLocation = slot.vb->GetGPUVirtualAddress();
            vbv.SizeInBytes    = static_cast<UINT>(slot.vb->GetDesc().Width);
            vbv.StrideInBytes  = sizeof(GpuVertex);
            D3D12_INDEX_BUFFER_VIEW ibv{};
            ibv.BufferLocation = slot.ib->GetGPUVirtualAddress();
            ibv.SizeInBytes    = slot.indexCount * static_cast<UINT>(sizeof(uint32_t));
            ibv.Format         = DXGI_FORMAT_R32_UINT;
            m_cmd->IASetVertexBuffers(0, 1, &vbv);
            m_cmd->IASetIndexBuffer(&ibv);
            m_cmd->DrawIndexedInstanced(slot.indexCount, 1, 0, 0, 0);
        }

        void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override
        {
            if (!m_renderer || geometry == 0 || geometry > m_geometry.size())
                return;
            releaseGeo(*m_renderer, m_geometry[static_cast<size_t>(geometry - 1)]);
        }

        Rml::TextureHandle LoadTexture(Rml::Vector2i& texture_dimensions, const Rml::String& source) override
        {
            texture_dimensions = Rml::Vector2i(0, 0);
            if (!m_renderer)
                return 0;
            const std::filesystem::path path = resolveRmlContentFile(source);
            if (path.empty())
            {
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi: texture not found: {}", source);
                return 0;
            }
            Dark::Image image;
            if (!image.createFromFile(path))
            {
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi: texture decode failed: {}", source);
                return 0;
            }
            std::vector<uint8_t> premul;
            if (!premultiplyStraight(image, premul))
            {
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi: texture is not RGBA8: {}", source);
                return 0;
            }
            const Rml::TextureHandle handle = allocTex(0.0f);
            TexSlot&                 slot   = m_textures[static_cast<size_t>(handle - 1)];
            if (!slot.texture.createFromRGBA(*m_renderer, premul.data(), image.width(), image.height(), image.width() * 4u, Dark::Color::TextureUsage::Font))
            {
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi: texture upload failed: {}", source);
                slot.live = false;
                return 0;
            }
            texture_dimensions = Rml::Vector2i(static_cast<int>(image.width()), static_cast<int>(image.height()));
            return handle;
        }

        Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i source_dimensions) override
        {
            if (!m_renderer || source_dimensions.x <= 0 || source_dimensions.y <= 0)
                return 0;
            const size_t need = static_cast<size_t>(source_dimensions.x) * static_cast<size_t>(source_dimensions.y) * 4u;
            if (source.size() < need || !source.data())
                return 0;
            // Font rows are stored top to bottom, matching this UNORM upload. Do not flip V.
            const Rml::TextureHandle handle = allocTex(0.0f);
            TexSlot&                 slot   = m_textures[static_cast<size_t>(handle - 1)];
            if (!slot.texture.createFromRGBA(*m_renderer, source.data(), static_cast<uint32_t>(source_dimensions.x), static_cast<uint32_t>(source_dimensions.y),
                    static_cast<uint32_t>(source_dimensions.x) * 4u, Dark::Color::TextureUsage::Font))
            {
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi: generated texture upload failed");
                slot.live = false;
                return 0;
            }
            return handle;
        }

        void ReleaseTexture(Rml::TextureHandle texture) override
        {
            if (!m_renderer || texture == 0 || texture > m_textures.size())
                return;
            releaseTex(*m_renderer, m_textures[static_cast<size_t>(texture - 1)]);
        }

        void EnableScissorRegion(bool enable) override
        {
            m_scissorEnabled = enable;
            applyScissor();
        }

        void SetScissorRegion(Rml::Rectanglei region) override
        {
            m_region = region;
            if (m_scissorEnabled)
                applyScissor();
        }

        void SetTransform(const Rml::Matrix4f* transform) override
        {
            if (!transform)
                setIdentity(m_transform);
            else
                std::memcpy(m_transform, transform->data(), sizeof(m_transform));
        }

        // Stencil lives on a UI-only D24S8 target. The scene depth stays D32_FLOAT with no stencil.
        void EnableClipMask(bool enable) override
        {
            if (!enable)
            {
                m_clipOn   = false;
                m_maskDraw = MaskDraw::None;
                bindColorTarget();
                return;
            }
            if (!ensureStencil())
            {
                m_clipOn = false;
                return;
            }
            m_clipOn = true;
            bindStencilTarget();
            if (m_cmd)
                m_cmd->OMSetStencilRef(m_stencilRef);
        }

        void RenderToClipMask(Rml::ClipMaskOperation operation, Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation) override
        {
            if (!m_clipOn || geometry == 0 || !ensureStencil())
                return;
            bindStencilTarget();
            m_maskWriteRef = 1;
            if (operation == Rml::ClipMaskOperation::Set)
            {
                clearStencil(0);
                m_stencilRef   = 1;
                m_maskDraw     = MaskDraw::Replace;
                m_maskWriteRef = 1;
            }
            else if (operation == Rml::ClipMaskOperation::SetInverse)
            {
                clearStencil(1);
                m_stencilRef   = 1;
                m_maskDraw     = MaskDraw::Replace;
                m_maskWriteRef = 0;
            }
            else
            {
                if (m_stencilRef < 255u)
                    ++m_stencilRef;
                m_maskDraw     = MaskDraw::Increment;
                m_maskWriteRef = 1;
            }
            RenderGeometry(geometry, translation, 0);
            m_maskDraw = MaskDraw::None;
            if (m_cmd)
                m_cmd->OMSetStencilRef(m_stencilRef);
        }

        // Offscreen color targets for filter: blur and filter: opacity. Layer 0 stays the back buffer.
        Rml::LayerHandle PushLayer() override
        {
            if (!m_cmd || !m_psoFullBlur || !ensureLayers() || m_layerCount >= kLayerSlots)
            {
                if (!m_loggedLayerLimit)
                {
                    m_loggedLayerLimit = true;
                    DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi layer push failed");
                }
                return 0;
            }
            const int slot = m_layerCount++;
            LayerTex& layer = m_layers[slot];
            toRenderTarget(layer);
            const D3D12_CPU_DESCRIPTOR_HANDLE dsv = (m_clipOn && m_dsvCpu.ptr != 0) ? m_dsvCpu : D3D12_CPU_DESCRIPTOR_HANDLE{};
            m_cmd->OMSetRenderTargets(1, &layer.rtv, FALSE, dsv.ptr != 0 ? &dsv : nullptr);
            // Must match the clear value stored on the layer texture (warning #820).
            const float clearColor[4] = {};
            m_cmd->ClearRenderTargetView(layer.rtv, clearColor, 0, nullptr);
            return static_cast<Rml::LayerHandle>(slot + 1);
        }

        void PopLayer() override
        {
            if (m_layerCount > 0)
                --m_layerCount;
            bindColorTarget();
        }

        void CompositeLayers(Rml::LayerHandle source, Rml::LayerHandle destination, Rml::BlendMode blend_mode, Rml::Span<const Rml::CompiledFilterHandle> filters) override
        {
            if (!m_cmd || !m_psoFullComposite)
                return;
            LayerTex* src = nullptr;
            if (source == 0)
            {
                if (!copyBackBuffer())
                {
                    if (!m_loggedBackdropFail)
                    {
                        m_loggedBackdropFail = true;
                        DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi backdrop copy failed");
                    }
                    return;
                }
                src = &m_backdrop;
                if (!m_loggedBackdrop)
                {
                    m_loggedBackdrop = true;
                    DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi backdrop copy {}x{}", m_layerW, m_layerH);
                }
            }
            else
                src = layerByHandle(source);
            if (!src)
            {
                if (!m_loggedLayerSource)
                {
                    m_loggedLayerSource = true;
                    DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi layer source is the back buffer");
                }
                return;
            }

            // 0 blur, 1 color matrix, 2 mask, 3 drop shadow. Applied in stylesheet order.
            struct Pass
            {
                int          kind   = 0;
                float        sigma  = 0.0f;
                float        ox     = 0.0f;
                float        oy     = 0.0f;
                float        color[4]{};
                const float* matrix = nullptr;
            };
            Pass  passes[8];
            int   passCount = 0;
            float opacity   = 1.0f;
            bool  dropped   = false;
            for (Rml::CompiledFilterHandle handle : filters)
            {
                if (handle == 0 || handle > m_filters.size())
                    continue;
                const FilterSlot& slot = m_filters[static_cast<size_t>(handle - 1)];
                if (!slot.live)
                    continue;
                if (slot.mask)
                {
                    if (!m_psoFullMask || !m_mask.res)
                    {
                        if (!m_loggedMaskFail)
                        {
                            m_loggedMaskFail = true;
                            DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi mask image failed");
                        }
                        continue;
                    }
                    if (passCount >= 8)
                    {
                        dropped = true;
                        continue;
                    }
                    passes[passCount++].kind = 2;
                }
                else if (slot.blur)
                {
                    if (slot.sigma < 0.1f || !m_psoFullBlur)
                        continue;
                    if (passCount >= 8)
                    {
                        dropped = true;
                        continue;
                    }
                    passes[passCount].kind  = 0;
                    passes[passCount].sigma = slot.sigma;
                    ++passCount;
                }
                else if (slot.color)
                {
                    if (!m_psoFullColor)
                        continue;
                    if (passCount >= 8)
                    {
                        dropped = true;
                        continue;
                    }
                    passes[passCount].kind   = 1;
                    passes[passCount].matrix = slot.colorMatrix;
                    ++passCount;
                }
                else if (slot.drop)
                {
                    if (!m_psoFullDrop)
                        continue;
                    if (passCount >= 8)
                    {
                        dropped = true;
                        continue;
                    }
                    passes[passCount].kind  = 3;
                    passes[passCount].sigma = slot.sigma;
                    passes[passCount].ox    = slot.dropX;
                    passes[passCount].oy    = slot.dropY;
                    std::memcpy(passes[passCount].color, slot.dropColor, sizeof(float) * 4);
                    ++passCount;
                }
                else
                    opacity *= slot.opacity;
            }
            if (dropped && !m_loggedColorCap)
            {
                m_loggedColorCap = true;
                DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi color matrix keeps 8");
            }

            ID3D12PipelineState* composite = m_psoFullComposite.Get();
            const bool           clipDest  = m_clipOn && blend_mode != Rml::BlendMode::Replace && m_psoFullCompositeClip;
            if (blend_mode == Rml::BlendMode::Replace)
                composite = m_psoFullCopy.Get();
            else if (clipDest)
                composite = m_psoFullCompositeClip.Get();

            const float zeroWeights[8] = {};
            const float invW           = m_viewW > 0 ? 1.0f / static_cast<float>(m_viewW) : 1.0f;
            const float invH           = m_viewH > 0 ? 1.0f / static_cast<float>(m_viewH) : 1.0f;
            LayerTex*   current        = src;
            for (int i = 0; i < passCount; ++i)
            {
                const Pass& pass = passes[i];
                if (pass.kind == 0)
                {
                    float step       = 1.0f;
                    float weights[8] = {};
                    blurKernel(pass.sigma, step, weights);
                    if (current == &m_post[1])
                    {
                        bindPost(0);
                        drawFull(*current, m_psoFullBlur.Get(), 1.0f, step * invW, 0.0f, weights);
                        bindPost(1);
                        drawFull(m_post[0], m_psoFullBlur.Get(), 1.0f, 0.0f, step * invH, weights);
                        current = &m_post[1];
                    }
                    else
                    {
                        bindPost(1);
                        drawFull(*current, m_psoFullBlur.Get(), 1.0f, step * invW, 0.0f, weights);
                        bindPost(0);
                        drawFull(m_post[1], m_psoFullBlur.Get(), 1.0f, 0.0f, step * invH, weights);
                        current = &m_post[0];
                    }
                }
                else if (pass.kind == 1)
                {
                    const int dest = (current == &m_post[0]) ? 1 : 0;
                    bindPost(dest);
                    drawFull(*current, m_psoFullColor.Get(), 1.0f, 0.0f, 0.0f, zeroWeights, nullptr, pass.matrix);
                    current = &m_post[dest];
                }
                else if (pass.kind == 3)
                {
                    // Shadow from the element alpha, then the element blended back on top. A post-target source
                    // cannot also be the blur temp, so that chain skips the blur and keeps a hard shadow.
                    LayerTex* element       = current;
                    const bool elementIsPost = element == &m_post[0] || element == &m_post[1];
                    const int shadowIndex   = (element == &m_post[0]) ? 1 : 0;
                    float     shadowColor[8] = {};
                    std::memcpy(shadowColor, pass.color, sizeof(float) * 4);
                    bindPost(shadowIndex);
                    drawFull(*element, m_psoFullDrop.Get(), 1.0f, -pass.ox * invW, -pass.oy * invH, shadowColor);
                    LayerTex* shadow = &m_post[shadowIndex];
                    if (pass.sigma >= 0.5f && m_psoFullBlur && !elementIsPost)
                    {
                        float step         = 1.0f;
                        float blurWeights[8] = {};
                        blurKernel(pass.sigma, step, blurWeights);
                        if (shadow == &m_post[1])
                        {
                            bindPost(0);
                            drawFull(*shadow, m_psoFullBlur.Get(), 1.0f, step * invW, 0.0f, blurWeights);
                            bindPost(1);
                            drawFull(m_post[0], m_psoFullBlur.Get(), 1.0f, 0.0f, step * invH, blurWeights);
                            shadow = &m_post[1];
                        }
                        else
                        {
                            bindPost(1);
                            drawFull(*shadow, m_psoFullBlur.Get(), 1.0f, step * invW, 0.0f, blurWeights);
                            bindPost(0);
                            drawFull(m_post[1], m_psoFullBlur.Get(), 1.0f, 0.0f, step * invH, blurWeights);
                            shadow = &m_post[0];
                        }
                    }
                    bindPost(shadow == &m_post[0] ? 0 : 1);
                    drawFull(*element, m_psoFullComposite.Get(), 1.0f, 0.0f, 0.0f, zeroWeights);
                    current = shadow;
                }
                else
                {
                    const int dest = (current == &m_post[0]) ? 1 : 0;
                    bindPost(dest);
                    drawFull(*current, m_psoFullMask.Get(), 1.0f, 0.0f, 0.0f, zeroWeights, &m_mask);
                    current = &m_post[dest];
                }
            }
            bindLayerHandle(destination, clipDest);
            drawFull(*current, composite, opacity, 0.0f, 0.0f, zeroWeights);
            bindColorTarget();
        }

        Rml::CompiledFilterHandle CompileFilter(const Rml::String& name, const Rml::Dictionary& parameters) override
        {
            FilterSlot slot{};
            slot.live = true;
            if (name == "blur")
            {
                slot.blur  = true;
                slot.sigma = Rml::Get(parameters, "sigma", 1.0f);
            }
            else if (name == "opacity")
            {
                slot.opacity = Rml::Get(parameters, "value", 1.0f);
            }
            else if (name == "drop-shadow")
            {
                if (!m_psoFullDrop)
                    return 0;
                slot.drop  = true;
                slot.sigma = Rml::Get(parameters, "sigma", 0.0f);
                const Rml::Vector2f offset = Rml::Get(parameters, "offset", Rml::Vector2f(0.0f));
                slot.dropX = offset.x;
                slot.dropY = offset.y;
                const Rml::ColourbPremultiplied premul = Rml::Get(parameters, "color", Rml::Colourb()).ToPremultiplied();
                slot.dropColor[0] = static_cast<float>(premul.red) / 255.0f;
                slot.dropColor[1] = static_cast<float>(premul.green) / 255.0f;
                slot.dropColor[2] = static_cast<float>(premul.blue) / 255.0f;
                slot.dropColor[3] = static_cast<float>(premul.alpha) / 255.0f;
                if (!m_loggedDrop)
                {
                    m_loggedDrop = true;
                    DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi drop shadow");
                }
            }
            else if (m_psoFullColor && makeColorMatrix(name, parameters, slot.colorMatrix))
            {
                slot.color = true;
                if (!m_loggedColor)
                {
                    m_loggedColor = true;
                    DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi color matrix {}", name);
                }
            }
            else
                return 0;

            for (size_t i = 0; i < m_filters.size(); ++i)
            {
                if (!m_filters[i].live)
                {
                    m_filters[i] = slot;
                    return static_cast<Rml::CompiledFilterHandle>(i + 1);
                }
            }
            m_filters.push_back(slot);
            return static_cast<Rml::CompiledFilterHandle>(m_filters.size());
        }

        void ReleaseFilter(Rml::CompiledFilterHandle filter) override
        {
            if (filter == 0 || filter > m_filters.size())
                return;
            m_filters[static_cast<size_t>(filter - 1)] = FilterSlot{};
        }

        // func 0..5 matches PSGradient: linear, radial, conic, then the same three repeating.
        // Stop colors are already premultiplied. The constant buffer stays in upload memory.
        Rml::CompiledShaderHandle CompileShader(const Rml::String& name, const Rml::Dictionary& parameters) override
        {
            if (!m_renderer || !m_renderer->device() || !m_psoGradient)
                return 0;

            int           func = -1;
            Rml::Vector2f p(0.0f, 0.0f);
            Rml::Vector2f v(0.0f, 0.0f);
            if (name == "linear-gradient")
            {
                const bool repeating = Rml::Get(parameters, "repeating", false);
                func                 = repeating ? 3 : 0;
                p                    = Rml::Get(parameters, "p0", Rml::Vector2f(0.0f));
                v                    = Rml::Get(parameters, "p1", Rml::Vector2f(0.0f)) - p;
            }
            else if (name == "radial-gradient")
            {
                const bool repeating       = Rml::Get(parameters, "repeating", false);
                func                       = repeating ? 4 : 1;
                p                          = Rml::Get(parameters, "center", Rml::Vector2f(0.0f));
                const Rml::Vector2f radius = Rml::Get(parameters, "radius", Rml::Vector2f(1.0f));
                v.x                        = std::fabs(radius.x) > 1.0e-6f ? 1.0f / radius.x : 0.0f;
                v.y                        = std::fabs(radius.y) > 1.0e-6f ? 1.0f / radius.y : 0.0f;
            }
            else if (name == "conic-gradient")
            {
                const bool repeating = Rml::Get(parameters, "repeating", false);
                func                 = repeating ? 5 : 2;
                p                    = Rml::Get(parameters, "center", Rml::Vector2f(0.0f));
                const float angle    = Rml::Get(parameters, "angle", 0.0f);
                v.x                  = Rml::Math::Cos(angle);
                v.y                  = Rml::Math::Sin(angle);
            }
            else
                return 0;

            const Rml::Variant* stopsValue = Rml::GetIf(parameters, "color_stop_list");
            if (!stopsValue || stopsValue->GetType() != Rml::Variant::COLORSTOPLIST)
                return 0;
            const Rml::ColorStopList& stops = stopsValue->GetReference<Rml::ColorStopList>();
            int                       count = static_cast<int>(stops.size());
            if (count <= 0)
                return 0;
            if (count > 8)
            {
                if (!m_loggedGradientCap)
                {
                    m_loggedGradientCap = true;
                    DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi gradient keeps 8 stops");
                }
                count = 8;
            }

            GradientCb cb{};
            cb.meta[0]   = static_cast<float>(func);
            cb.meta[1]   = static_cast<float>(count);
            cb.meta[2]   = p.x;
            cb.meta[3]   = p.y;
            cb.vector[0] = v.x;
            cb.vector[1] = v.y;
            constexpr float scale = 1.0f / 255.0f;
            for (int i = 0; i < count; ++i)
            {
                const Rml::ColorStop& stop = stops[static_cast<size_t>(i)];
                float*                pos  = (i < 4) ? cb.pos0 : cb.pos1;
                pos[i & 3]                 = stop.position.number;
                float* color               = cb.color[i];
                color[0]                   = static_cast<float>(stop.color.red) * scale;
                color[1]                   = static_cast<float>(stop.color.green) * scale;
                color[2]                   = static_cast<float>(stop.color.blue) * scale;
                color[3]                   = static_cast<float>(stop.color.alpha) * scale;
            }

            alignas(16) unsigned char bytes[256]{};
            std::memcpy(bytes, &cb, sizeof(cb));
            ComPtr<ID3D12Resource> upload = createUpload(m_renderer->device(), bytes, 256, "RmlUi gradient buffer");
            if (!upload)
            {
                if (!m_loggedGradientBuf)
                {
                    m_loggedGradientBuf = true;
                    DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi gradient buffer failed");
                }
                return 0;
            }
            upload->SetName(L"DE.RmlUiGradient");
            if (m_gradientCompileLogs < 4)
            {
                ++m_gradientCompileLogs;
                DE_LOG_INFO(Dark::LogCategory::Render,
                    "RmlUi gradient shader {} stops {} color {:.2f} {:.2f} {:.2f} {:.2f} p {:.1f} {:.1f} v {:.1f} {:.1f}",
                    name, count, cb.color[0][0], cb.color[0][1], cb.color[0][2], cb.color[0][3], p.x, p.y, v.x, v.y);
            }

            ShaderSlot stored{};
            stored.live = true;
            stored.cb   = std::move(upload);
            for (size_t i = 0; i < m_shaders.size(); ++i)
            {
                if (!m_shaders[i].live)
                {
                    m_shaders[i] = std::move(stored);
                    return static_cast<Rml::CompiledShaderHandle>(i + 1);
                }
            }
            m_shaders.push_back(std::move(stored));
            return static_cast<Rml::CompiledShaderHandle>(m_shaders.size());
        }

        void RenderShader(Rml::CompiledShaderHandle shader, Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle) override
        {
            if (!m_loggedGradientDraw)
            {
                m_loggedGradientDraw = true;
                UINT indices = 0;
                if (geometry != 0 && geometry <= m_geometry.size())
                    indices = m_geometry[static_cast<size_t>(geometry - 1)].indexCount;
                DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi gradient draw shader {} geometry {} indices {} clip {} cmd {}",
                    static_cast<unsigned>(shader), static_cast<unsigned>(geometry), indices, m_clipOn ? 1 : 0, m_cmd ? 1 : 0);
            }
            if (!m_cmd || !m_root || shader == 0 || shader > m_shaders.size() || geometry == 0 || geometry > m_geometry.size())
                return;
            const ShaderSlot& compiled = m_shaders[static_cast<size_t>(shader - 1)];
            GeoSlot&          slot     = m_geometry[static_cast<size_t>(geometry - 1)];
            if (!compiled.live || !compiled.cb || !slot.live || !slot.vb || !slot.ib || slot.indexCount == 0)
                return;

            ID3D12PipelineState* pso = m_clipOn ? m_psoGradientClip.Get() : m_psoGradient.Get();
            if (!pso)
                return;

            float translate[16];
            setIdentity(translate);
            translate[12] = translation.x;
            translate[13] = translation.y;
            float world[16];
            multiply(m_transform, translate, world);
            float finalM[16];
            multiply(m_projection, world, finalM);

            float constants[17];
            std::memcpy(constants, finalM, sizeof(finalM));
            constants[16] = 0.0f;

            // SetDescriptorHeaps clears descriptor tables. Bind the white SRV first, then the root CBV.
            m_cmd->SetGraphicsRootSignature(m_root.Get());
            m_cmd->SetPipelineState(pso);
            if (m_clipOn)
                m_cmd->OMSetStencilRef(m_stencilRef);
            m_cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            if (m_white.valid())
                m_white.bind(m_cmd, 1);
            m_cmd->SetGraphicsRoot32BitConstants(0, 17, constants, 0);
            m_cmd->SetGraphicsRootConstantBufferView(2, compiled.cb->GetGPUVirtualAddress());

            D3D12_VERTEX_BUFFER_VIEW vbv{};
            vbv.BufferLocation = slot.vb->GetGPUVirtualAddress();
            vbv.SizeInBytes    = static_cast<UINT>(slot.vb->GetDesc().Width);
            vbv.StrideInBytes  = sizeof(GpuVertex);
            D3D12_INDEX_BUFFER_VIEW ibv{};
            ibv.BufferLocation = slot.ib->GetGPUVirtualAddress();
            ibv.SizeInBytes    = slot.indexCount * static_cast<UINT>(sizeof(uint32_t));
            ibv.Format         = DXGI_FORMAT_R32_UINT;
            m_cmd->IASetVertexBuffers(0, 1, &vbv);
            m_cmd->IASetIndexBuffer(&ibv);
            m_cmd->DrawIndexedInstanced(slot.indexCount, 1, 0, 0, 0);
        }

        void ReleaseShader(Rml::CompiledShaderHandle shader) override
        {
            if (!m_renderer || shader == 0 || shader > m_shaders.size())
                return;
            releaseShaderSlot(*m_renderer, m_shaders[static_cast<size_t>(shader - 1)]);
        }

        // Box-shadow bakes the current layer inside the scissor into a texture. Top-left stays top-left.
        Rml::TextureHandle SaveLayerAsTexture() override
        {
            if (!m_cmd || !m_renderer || !m_renderer->device() || m_layerCount <= 0)
            {
                if (!m_loggedShadowFail)
                {
                    m_loggedShadowFail = true;
                    DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi box shadow texture failed");
                }
                return 0;
            }
            LayerTex& layer = m_layers[m_layerCount - 1];
            if (!layer.res)
                return 0;

            const D3D12_RECT region = scissorRect();
            const UINT       w      = static_cast<UINT>(region.right - region.left);
            const UINT       h      = static_cast<UINT>(region.bottom - region.top);
            if (w == 0 || h == 0)
                return 0;

            ID3D12Device* device = m_renderer->device();
            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width            = w;
            desc.Height           = h;
            desc.DepthOrArraySize = 1;
            desc.MipLevels        = 1;
            desc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;

            ComPtr<ID3D12Resource> copy;
            if (failedHr(Dark::createCommittedResource(device, heapProps, D3D12_HEAP_FLAG_NONE, desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&copy)),
                    "RmlUi box shadow texture"))
                return 0;
            Dark::trackResource(copy.Get(), D3D12_RESOURCE_STATE_COMMON);
            copy->SetName(L"DE.RmlUiBoxShadow");

            D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc{};
            srvHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            srvHeapDesc.NumDescriptors = 1;
            srvHeapDesc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            ComPtr<ID3D12DescriptorHeap> srvHeap;
            if (failedHr(device->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&srvHeap)), "RmlUi box shadow srv"))
            {
                Dark::forgetResource(copy.Get());
                m_renderer->deferRelease(copy.Get());
                return 0;
            }
            srvHeap->SetName(L"DE.RmlUiBoxShadowSrv");
            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
            srvDesc.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2D.MipLevels     = 1;
            device->CreateShaderResourceView(copy.Get(), &srvDesc, srvHeap->GetCPUDescriptorHandleForHeapStart());

            // The layer is bound as a render target. Unbind it before the copy barrier.
            m_cmd->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
            {
                Dark::EnhancedBarrierList barriers(m_cmd);
                barriers.transitionTo(layer.res.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE);
                barriers.transitionTo(copy.Get(), D3D12_RESOURCE_STATE_COPY_DEST);
            }
            D3D12_TEXTURE_COPY_LOCATION src{};
            src.pResource        = layer.res.Get();
            src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            src.SubresourceIndex = 0;
            D3D12_TEXTURE_COPY_LOCATION dst = src;
            dst.pResource                   = copy.Get();
            D3D12_BOX box{};
            box.left   = static_cast<UINT>(region.left);
            box.top    = static_cast<UINT>(region.top);
            box.front  = 0;
            box.right  = static_cast<UINT>(region.right);
            box.bottom = static_cast<UINT>(region.bottom);
            box.back   = 1;
            m_cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
            {
                Dark::EnhancedBarrierList barriers(m_cmd);
                barriers.transitionTo(layer.res.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
                barriers.transitionTo(copy.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            }
            bindColorTarget();

            const Rml::TextureHandle handle = allocTex(0.0f);
            TexSlot&                 slot   = m_textures[static_cast<size_t>(handle - 1)];
            slot.copy                      = std::move(copy);
            slot.srvHeap                   = std::move(srvHeap);
            slot.srv                       = slot.srvHeap->GetGPUDescriptorHandleForHeapStart();
            if (!m_loggedShadow)
            {
                m_loggedShadow = true;
                DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi box shadow texture {}x{}", w, h);
            }
            return handle;
        }

        // The mask decorator has already been drawn into the top layer. Keep a full-window copy; the layer is popped next.
        Rml::CompiledFilterHandle SaveLayerAsMaskImage() override
        {
            if (!m_cmd || !m_psoFullMask || m_layerCount <= 0 || !ensureLayers())
            {
                if (!m_loggedMaskFail)
                {
                    m_loggedMaskFail = true;
                    DE_LOG_WARN(Dark::LogCategory::Render, "RmlUi mask image failed");
                }
                return 0;
            }
            LayerTex& layer = m_layers[m_layerCount - 1];
            if (!layer.res || !m_mask.res)
                return 0;

            m_cmd->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
            {
                Dark::EnhancedBarrierList barriers(m_cmd);
                barriers.transitionTo(layer.res.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE);
                barriers.transitionTo(m_mask.res.Get(), D3D12_RESOURCE_STATE_COPY_DEST);
            }
            D3D12_TEXTURE_COPY_LOCATION src{};
            src.pResource        = layer.res.Get();
            src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            src.SubresourceIndex = 0;
            D3D12_TEXTURE_COPY_LOCATION dst = src;
            dst.pResource                   = m_mask.res.Get();
            D3D12_BOX box{};
            box.right  = m_layerW;
            box.bottom = m_layerH;
            box.back   = 1;
            m_cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
            {
                Dark::EnhancedBarrierList barriers(m_cmd);
                barriers.transitionTo(layer.res.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
                barriers.transitionTo(m_mask.res.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            }
            bindColorTarget();

            FilterSlot slot{};
            slot.live = true;
            slot.mask = true;
            for (size_t i = 0; i < m_filters.size(); ++i)
            {
                if (!m_filters[i].live)
                {
                    m_filters[i] = slot;
                    if (!m_loggedMask)
                    {
                        m_loggedMask = true;
                        DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi mask image {}x{}", m_layerW, m_layerH);
                    }
                    return static_cast<Rml::CompiledFilterHandle>(i + 1);
                }
            }
            m_filters.push_back(slot);
            if (!m_loggedMask)
            {
                m_loggedMask = true;
                DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi mask image {}x{}", m_layerW, m_layerH);
            }
            return static_cast<Rml::CompiledFilterHandle>(m_filters.size());
        }

    private:
        Rml::CompiledGeometryHandle allocGeo()
        {
            for (size_t i = 0; i < m_geometry.size(); ++i)
            {
                if (!m_geometry[i].live)
                {
                    m_geometry[i]      = GeoSlot{};
                    m_geometry[i].live = true;
                    return static_cast<Rml::CompiledGeometryHandle>(i + 1);
                }
            }
            m_geometry.push_back(GeoSlot{});
            m_geometry.back().live = true;
            return static_cast<Rml::CompiledGeometryHandle>(m_geometry.size());
        }

        Rml::TextureHandle allocTex(float flipV)
        {
            for (size_t i = 0; i < m_textures.size(); ++i)
            {
                if (!m_textures[i].live)
                {
                    m_textures[i]       = TexSlot{};
                    m_textures[i].live  = true;
                    m_textures[i].flipV = flipV;
                    return static_cast<Rml::TextureHandle>(i + 1);
                }
            }
            m_textures.push_back(TexSlot{});
            m_textures.back().live  = true;
            m_textures.back().flipV = flipV;
            return static_cast<Rml::TextureHandle>(m_textures.size());
        }

        static void releaseGeo(Dark::Renderer& renderer, GeoSlot& slot)
        {
            renderer.deferRelease(slot.vb.Get());
            renderer.deferRelease(slot.ib.Get());
            slot.vb.Reset();
            slot.ib.Reset();
            slot.live       = false;
            slot.indexCount = 0;
        }

        static void releaseShaderSlot(Dark::Renderer& renderer, ShaderSlot& slot)
        {
            renderer.deferRelease(slot.cb.Get());
            slot.cb.Reset();
            slot.live = false;
        }

        static void releaseTex(Dark::Renderer& renderer, TexSlot& slot)
        {
            if (slot.texture.valid())
                slot.texture.deferRelease(renderer);
            if (slot.copy)
            {
                Dark::forgetResource(slot.copy.Get());
                renderer.deferRelease(slot.copy.Get());
                slot.copy.Reset();
            }
            if (slot.srvHeap)
            {
                renderer.deferRelease(slot.srvHeap.Get());
                slot.srvHeap.Reset();
            }
            slot.srv   = {};
            slot.live  = false;
            slot.flipV = 0.0f;
        }

        enum class MaskDraw
        {
            None,
            Replace,
            Increment
        };

        bool createExtraPso(ID3D12Device* device, ID3DBlob* vs, ID3DBlob* ps, const D3D12_INPUT_ELEMENT_DESC* layout, UINT8 colorWrite,
            const D3D12_DEPTH_STENCIL_DESC& depth, ComPtr<ID3D12PipelineState>& out, const wchar_t* name)
        {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
            pso.pRootSignature                                = m_root.Get();
            pso.VS                                            = { vs->GetBufferPointer(), vs->GetBufferSize() };
            pso.PS                                            = { ps->GetBufferPointer(), ps->GetBufferSize() };
            pso.SampleMask                                    = UINT_MAX;
            pso.BlendState.RenderTarget[0].BlendEnable       = colorWrite != 0;
            pso.BlendState.RenderTarget[0].SrcBlend          = D3D12_BLEND_ONE;
            pso.BlendState.RenderTarget[0].DestBlend         = D3D12_BLEND_INV_SRC_ALPHA;
            pso.BlendState.RenderTarget[0].BlendOp           = D3D12_BLEND_OP_ADD;
            pso.BlendState.RenderTarget[0].SrcBlendAlpha     = D3D12_BLEND_ONE;
            pso.BlendState.RenderTarget[0].DestBlendAlpha    = D3D12_BLEND_INV_SRC_ALPHA;
            pso.BlendState.RenderTarget[0].BlendOpAlpha      = D3D12_BLEND_OP_ADD;
            pso.BlendState.RenderTarget[0].RenderTargetWriteMask = colorWrite;
            pso.RasterizerState.FillMode                      = D3D12_FILL_MODE_SOLID;
            pso.RasterizerState.CullMode                      = D3D12_CULL_MODE_NONE;
            pso.RasterizerState.DepthClipEnable               = TRUE;
            pso.DepthStencilState                             = depth;
            pso.InputLayout                                   = { layout, 3 };
            pso.PrimitiveTopologyType                         = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pso.NumRenderTargets                              = 1;
            pso.RTVFormats[0]                                 = DXGI_FORMAT_R8G8B8A8_UNORM;
            pso.DSVFormat                                     = DXGI_FORMAT_D24_UNORM_S8_UINT;
            pso.SampleDesc                                    = { 1, 0 };
            if (failedHr(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&out)), "RmlUi clip mask PSO"))
                return false;
            out->SetName(name);
            return true;
        }

        bool createFullPso(ID3D12Device* device, ID3DBlob* vs, ID3DBlob* ps, bool blend, bool stencil, ComPtr<ID3D12PipelineState>& out, const wchar_t* name)
        {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
            pso.pRootSignature                                    = m_root.Get();
            pso.VS                                                = { vs->GetBufferPointer(), vs->GetBufferSize() };
            pso.PS                                                = { ps->GetBufferPointer(), ps->GetBufferSize() };
            pso.SampleMask                                        = UINT_MAX;
            pso.BlendState.RenderTarget[0].BlendEnable           = blend;
            pso.BlendState.RenderTarget[0].SrcBlend              = D3D12_BLEND_ONE;
            pso.BlendState.RenderTarget[0].DestBlend             = D3D12_BLEND_INV_SRC_ALPHA;
            pso.BlendState.RenderTarget[0].BlendOp               = D3D12_BLEND_OP_ADD;
            pso.BlendState.RenderTarget[0].SrcBlendAlpha         = D3D12_BLEND_ONE;
            pso.BlendState.RenderTarget[0].DestBlendAlpha        = D3D12_BLEND_INV_SRC_ALPHA;
            pso.BlendState.RenderTarget[0].BlendOpAlpha          = D3D12_BLEND_OP_ADD;
            pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            pso.RasterizerState.FillMode                          = D3D12_FILL_MODE_SOLID;
            pso.RasterizerState.CullMode                          = D3D12_CULL_MODE_NONE;
            pso.RasterizerState.DepthClipEnable                   = TRUE;
            pso.DepthStencilState                                 = stencil ? stencilState(D3D12_COMPARISON_FUNC_EQUAL, D3D12_STENCIL_OP_KEEP) : D3D12_DEPTH_STENCIL_DESC{};
            pso.DepthStencilState.DepthEnable                     = FALSE;
            pso.DepthStencilState.DepthWriteMask                  = D3D12_DEPTH_WRITE_MASK_ZERO;
            pso.PrimitiveTopologyType                             = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pso.NumRenderTargets                                  = 1;
            pso.RTVFormats[0]                                     = DXGI_FORMAT_R8G8B8A8_UNORM;
            pso.DSVFormat                                         = stencil ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_UNKNOWN;
            pso.SampleDesc                                        = { 1, 0 };
            if (failedHr(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&out)), "RmlUi layer PSO"))
                return false;
            out->SetName(name);
            return true;
        }

        bool ensureStencil()
        {
            if (!m_renderer || !m_renderer->device() || !m_psoClip || m_viewW <= 0 || m_viewH <= 0)
                return false;
            const UINT w = static_cast<UINT>(m_viewW);
            const UINT h = static_cast<UINT>(m_viewH);
            if (m_stencil && m_stencilW == w && m_stencilH == h)
                return true;
            if (m_stencilFailW == w && m_stencilFailH == h)
                return false;

            ID3D12Device* device = m_renderer->device();
            if (!m_dsvHeap)
            {
                D3D12_DESCRIPTOR_HEAP_DESC heap{};
                heap.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
                heap.NumDescriptors = 1;
                if (failedHr(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_dsvHeap)), "RmlUi clip mask heap"))
                {
                    m_stencilFailW = w;
                    m_stencilFailH = h;
                    return false;
                }
                m_dsvHeap->SetName(L"DE.RmlUiClipDsvHeap");
                m_dsvCpu = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
            }

            if (m_stencil)
            {
                m_renderer->deferRelease(m_stencil.Get());
                m_stencil.Reset();
            }

            D3D12_HEAP_PROPERTIES heapProps{};
            heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

            D3D12_RESOURCE_DESC desc{};
            desc.Dimension          = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width              = w;
            desc.Height             = h;
            desc.DepthOrArraySize   = 1;
            desc.MipLevels          = 1;
            desc.Format             = DXGI_FORMAT_R24G8_TYPELESS;
            desc.SampleDesc.Count   = 1;
            desc.Flags              = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            desc.Layout             = D3D12_TEXTURE_LAYOUT_UNKNOWN;

            D3D12_CLEAR_VALUE clear{};
            clear.Format               = DXGI_FORMAT_D24_UNORM_S8_UINT;
            clear.DepthStencil.Depth   = 1.0f;
            clear.DepthStencil.Stencil = 0;

            if (failedHr(device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
                    IID_PPV_ARGS(&m_stencil)),
                    "RmlUi clip mask stencil"))
            {
                m_stencilFailW = w;
                m_stencilFailH = h;
                return false;
            }
            m_stencil->SetName(L"DE.RmlUiClipStencil");

            D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
            dsv.Format        = DXGI_FORMAT_D24_UNORM_S8_UINT;
            dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
            device->CreateDepthStencilView(m_stencil.Get(), &dsv, m_dsvCpu);
            m_stencilW     = w;
            m_stencilH     = h;
            m_stencilFailW = 0;
            m_stencilFailH = 0;
            DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi clip mask stencil {}x{}", w, h);
            return true;
        }

        void bindStencilTarget()
        {
            bindColorTarget();
        }

        void bindColorTarget()
        {
            if (m_layerCount > 0)
                bindLayerSlot(m_layerCount - 1, m_clipOn);
            else
                bindLayerHandle(0, m_clipOn);
        }

        void bindLayerHandle(Rml::LayerHandle handle, bool withStencil)
        {
            if (!m_cmd || !m_renderer)
                return;
            D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
            if (handle == 0)
                rtv = m_renderer->backBufferRtv();
            else if (LayerTex* layer = layerByHandle(handle))
            {
                toRenderTarget(*layer);
                rtv = layer->rtv;
            }
            if (rtv.ptr == 0)
                return;
            const bool stencil = withStencil && m_dsvCpu.ptr != 0;
            m_cmd->OMSetRenderTargets(1, &rtv, FALSE, stencil ? &m_dsvCpu : nullptr);
        }

        void bindLayerSlot(int slot, bool withStencil)
        {
            if (slot < 0 || slot >= kLayerSlots)
                return;
            bindLayerHandle(static_cast<Rml::LayerHandle>(slot + 1), withStencil);
        }

        void bindPost(int index)
        {
            if (!m_cmd || index < 0 || index > 1)
                return;
            toRenderTarget(m_post[index]);
            m_cmd->OMSetRenderTargets(1, &m_post[index].rtv, FALSE, nullptr);
        }

        // Declared before the methods that name them. MSVC parses an in-class signature before later nested types.
        static constexpr int kLayerSlots = 4;

        struct LayerTex
        {
            ComPtr<ID3D12Resource>      res;
            D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
            D3D12_GPU_DESCRIPTOR_HANDLE srv{};
        };

        struct FilterSlot
        {
            bool  live    = false;
            bool  blur    = false;
            bool  mask    = false;
            bool  color   = false;
            bool  drop    = false;
            float sigma   = 0.0f;
            float opacity = 1.0f;
            float dropX   = 0.0f;
            float dropY   = 0.0f;
            float dropColor[4]{};
            float colorMatrix[16]{};
        };

        void toRenderTarget(LayerTex& layer)
        {
            if (!m_cmd || !layer.res)
                return;
            Dark::EnhancedBarrierList barriers(m_cmd);
            barriers.transitionTo(layer.res.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
        }

        void toShaderResource(LayerTex& layer)
        {
            if (!m_cmd || !layer.res)
                return;
            Dark::EnhancedBarrierList barriers(m_cmd);
            barriers.transitionTo(layer.res.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }

        // backdrop-filter reads the back buffer. It is bound as a render target, so copy it before sampling.
        bool copyBackBuffer()
        {
            if (!m_cmd || !m_renderer || !ensureLayers() || !m_backdrop.res)
                return false;
            ID3D12Resource* back = m_renderer->backBufferResource();
            if (!back)
                return false;
            const D3D12_RESOURCE_DESC backDesc = back->GetDesc();
            if (backDesc.Width < m_layerW || backDesc.Height < m_layerH)
                return false;

            m_cmd->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
            {
                Dark::EnhancedBarrierList barriers(m_cmd);
                barriers.transitionTo(back, D3D12_RESOURCE_STATE_COPY_SOURCE);
                barriers.transitionTo(m_backdrop.res.Get(), D3D12_RESOURCE_STATE_COPY_DEST);
            }
            D3D12_TEXTURE_COPY_LOCATION src{};
            src.pResource        = back;
            src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            src.SubresourceIndex = 0;
            D3D12_TEXTURE_COPY_LOCATION dst = src;
            dst.pResource                   = m_backdrop.res.Get();
            D3D12_BOX box{};
            box.right  = m_layerW;
            box.bottom = m_layerH;
            box.back   = 1;
            m_cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
            {
                Dark::EnhancedBarrierList barriers(m_cmd);
                barriers.transitionTo(back, D3D12_RESOURCE_STATE_RENDER_TARGET);
                barriers.transitionTo(m_backdrop.res.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            }
            return true;
        }

        void drawFull(LayerTex& source, ID3D12PipelineState* pso, float opacity, float texelX, float texelY, const float weights[8],
            LayerTex* mask = nullptr, const float* colorMatrix = nullptr)
        {
            if (!m_cmd || !pso || !source.res || !m_layerSrvHeap || !m_root)
                return;
            toShaderResource(source);
            if (mask && mask->res)
                toShaderResource(*mask);
            float constants[32] = {};
            if (colorMatrix)
                std::memcpy(constants, colorMatrix, sizeof(float) * 16);
            constants[17] = opacity;
            constants[18]       = texelX;
            constants[19]       = texelY;
            const D3D12_RECT region = scissorRect();
            const float      width  = m_viewW > 0 ? static_cast<float>(m_viewW) : 1.0f;
            const float      height = m_viewH > 0 ? static_cast<float>(m_viewH) : 1.0f;
            constants[20]           = (static_cast<float>(region.left) + 0.5f) / width;
            constants[21]           = (static_cast<float>(region.top) + 0.5f) / height;
            constants[22]           = (static_cast<float>(region.right) - 0.5f) / width;
            constants[23]           = (static_cast<float>(region.bottom) - 0.5f) / height;
            if (constants[22] < constants[20])
                constants[22] = constants[20];
            if (constants[23] < constants[21])
                constants[23] = constants[21];
            std::memcpy(constants + 24, weights, sizeof(float) * 8);

            m_cmd->SetGraphicsRootSignature(m_root.Get());
            m_cmd->SetPipelineState(pso);
            ID3D12DescriptorHeap* heaps[] = { m_layerSrvHeap.Get() };
            m_cmd->SetDescriptorHeaps(1, heaps);
            m_cmd->SetGraphicsRootDescriptorTable(1, source.srv);
            if (mask && mask->res)
                m_cmd->SetGraphicsRootDescriptorTable(3, mask->srv);
            m_cmd->SetGraphicsRoot32BitConstants(0, 32, constants, 0);
            if (pso == m_psoFullCompositeClip.Get())
                m_cmd->OMSetStencilRef(m_stencilRef);
            m_cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            m_cmd->DrawInstanced(3, 1, 0, 0);
        }

        LayerTex* layerByHandle(Rml::LayerHandle handle)
        {
            if (handle == 0 || handle > static_cast<Rml::LayerHandle>(kLayerSlots))
                return nullptr;
            LayerTex& layer = m_layers[static_cast<size_t>(handle - 1)];
            if (!layer.res)
                return nullptr;
            return &layer;
        }

        bool ensureLayers()
        {
            if (!m_renderer || !m_renderer->device() || m_viewW <= 0 || m_viewH <= 0)
                return false;
            const UINT w = static_cast<UINT>(m_viewW);
            const UINT h = static_cast<UINT>(m_viewH);
            if (m_layers[0].res && m_backdrop.res && m_mask.res && m_layerW == w && m_layerH == h)
                return true;
            if (m_layerFailW == w && m_layerFailH == h)
                return false;

            ID3D12Device* device = m_renderer->device();
            if (!m_layerRtvHeap)
            {
                D3D12_DESCRIPTOR_HEAP_DESC rtvHeap{};
                rtvHeap.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
                rtvHeap.NumDescriptors = kLayerSlots + 4;
                D3D12_DESCRIPTOR_HEAP_DESC srvHeap = rtvHeap;
                srvHeap.Type                       = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
                srvHeap.Flags                      = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                if (failedHr(device->CreateDescriptorHeap(&rtvHeap, IID_PPV_ARGS(&m_layerRtvHeap)), "RmlUi layer RTV heap")
                    || failedHr(device->CreateDescriptorHeap(&srvHeap, IID_PPV_ARGS(&m_layerSrvHeap)), "RmlUi layer SRV heap"))
                {
                    m_layerFailW = w;
                    m_layerFailH = h;
                    return false;
                }
                m_layerRtvHeap->SetName(L"DE.RmlUiLayerRtvHeap");
                m_layerSrvHeap->SetName(L"DE.RmlUiLayerSrvHeap");
                m_layerRtvStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
                m_layerSrvStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            }

            bool ok = true;
            for (int i = 0; i < kLayerSlots; ++i)
                ok = createLayerTex(device, m_layers[i], i, w, h) && ok;
            ok = createLayerTex(device, m_post[0], kLayerSlots, w, h) && ok;
            ok = createLayerTex(device, m_post[1], kLayerSlots + 1, w, h) && ok;
            ok = createLayerTex(device, m_backdrop, kLayerSlots + 2, w, h) && ok;
            ok = createLayerTex(device, m_mask, kLayerSlots + 3, w, h) && ok;
            if (m_backdrop.res)
                m_backdrop.res->SetName(L"DE.RmlUiBackdrop");
            if (m_mask.res)
                m_mask.res->SetName(L"DE.RmlUiMask");
            if (!ok)
            {
                m_layerFailW = w;
                m_layerFailH = h;
                return false;
            }
            m_layerW     = w;
            m_layerH     = h;
            m_layerFailW = 0;
            m_layerFailH = 0;
            DE_LOG_INFO(Dark::LogCategory::Render, "RmlUi layer {}x{}", w, h);
            return true;
        }

        bool createLayerTex(ID3D12Device* device, LayerTex& layer, int slot, UINT w, UINT h)
        {
            if (layer.res)
            {
                Dark::forgetResource(layer.res.Get());
                if (m_renderer)
                    m_renderer->deferRelease(layer.res.Get());
                layer.res.Reset();
            }

            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width            = w;
            desc.Height           = h;
            desc.DepthOrArraySize = 1;
            desc.MipLevels        = 1;
            desc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Flags            = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            desc.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;

            // Transparent black. PushLayer clears to the same color, which keeps warning #820 quiet.
            D3D12_CLEAR_VALUE clear{};
            clear.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            if (failedHr(Dark::createCommittedResource(device, heap, D3D12_HEAP_FLAG_NONE, desc, D3D12_RESOURCE_STATE_RENDER_TARGET, &clear, IID_PPV_ARGS(&layer.res)),
                    "RmlUi layer target"))
                return false;
            Dark::trackResource(layer.res.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
            wchar_t name[32] = {};
            swprintf_s(name, L"DE.RmlUiLayer%u", static_cast<unsigned>(slot));
            layer.res->SetName(name);

            D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_layerRtvHeap->GetCPUDescriptorHandleForHeapStart();
            D3D12_CPU_DESCRIPTOR_HANDLE srv = m_layerSrvHeap->GetCPUDescriptorHandleForHeapStart();
            rtv.ptr += static_cast<SIZE_T>(slot) * m_layerRtvStride;
            srv.ptr += static_cast<SIZE_T>(slot) * m_layerSrvStride;
            D3D12_RENDER_TARGET_VIEW_DESC rtvDesc{};
            rtvDesc.Format        = DXGI_FORMAT_R8G8B8A8_UNORM;
            rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            device->CreateRenderTargetView(layer.res.Get(), &rtvDesc, rtv);
            D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
            srvDesc.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
            srvDesc.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvDesc.Texture2D.MipLevels     = 1;
            device->CreateShaderResourceView(layer.res.Get(), &srvDesc, srv);
            layer.rtv = rtv;
            layer.srv = m_layerSrvHeap->GetGPUDescriptorHandleForHeapStart();
            layer.srv.ptr += static_cast<UINT64>(slot) * m_layerSrvStride;
            return true;
        }

        void releaseLayerTextures(Dark::Renderer& renderer)
        {
            for (LayerTex& layer : m_layers)
                releaseOneLayer(renderer, layer);
            for (LayerTex& layer : m_post)
                releaseOneLayer(renderer, layer);
            releaseOneLayer(renderer, m_backdrop);
            releaseOneLayer(renderer, m_mask);
            m_layerRtvHeap.Reset();
            m_layerSrvHeap.Reset();
            m_layerW     = 0;
            m_layerH     = 0;
            m_layerFailW = 0;
            m_layerFailH = 0;
            m_filters.clear();
        }

        static void releaseOneLayer(Dark::Renderer& renderer, LayerTex& layer)
        {
            if (!layer.res)
                return;
            Dark::forgetResource(layer.res.Get());
            renderer.deferRelease(layer.res.Get());
            layer.res.Reset();
            layer.rtv = {};
            layer.srv = {};
        }

        void clearStencil(UINT8 value)
        {
            if (!m_cmd || m_dsvCpu.ptr == 0)
                return;
            if (!m_scissorEnabled)
            {
                m_cmd->ClearDepthStencilView(m_dsvCpu, D3D12_CLEAR_FLAG_STENCIL, 1.0f, value, 0, nullptr);
                return;
            }
            const D3D12_RECT rect = scissorRect();
            m_cmd->ClearDepthStencilView(m_dsvCpu, D3D12_CLEAR_FLAG_STENCIL, 1.0f, value, 1, &rect);
        }

        D3D12_RECT scissorRect() const
        {
            D3D12_RECT rect{};
            if (!m_scissorEnabled)
            {
                rect.right  = m_viewW;
                rect.bottom = m_viewH;
                return rect;
            }
            int left   = m_region.Left();
            int top    = m_region.Top();
            int right  = m_region.Right();
            int bottom = m_region.Bottom();
            if (left < 0)
                left = 0;
            if (top < 0)
                top = 0;
            if (right > m_viewW)
                right = m_viewW;
            if (bottom > m_viewH)
                bottom = m_viewH;
            if (right < left)
                right = left;
            if (bottom < top)
                bottom = top;
            rect.left   = left;
            rect.top    = top;
            rect.right  = right;
            rect.bottom = bottom;
            return rect;
        }

        void applyScissor()
        {
            if (!m_cmd)
                return;
            const D3D12_RECT rect = scissorRect();
            m_cmd->RSSetScissorRects(1, &rect);
        }

        Dark::Renderer*        m_renderer       = nullptr;
        ID3D12GraphicsCommandList* m_cmd        = nullptr;
        ComPtr<ID3D12RootSignature> m_root;
        ComPtr<ID3D12PipelineState> m_pso;
        ComPtr<ID3D12PipelineState> m_psoClip;
        ComPtr<ID3D12PipelineState> m_psoMaskReplace;
        ComPtr<ID3D12PipelineState> m_psoMaskIncr;
        ComPtr<ID3D12Resource>      m_stencil;
        ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
        D3D12_CPU_DESCRIPTOR_HANDLE m_dsvCpu{};
        Dark::Texture2D        m_white;
        std::vector<GeoSlot>   m_geometry;
        std::vector<TexSlot>   m_textures;
        float                  m_projection[16]{};
        float                  m_transform[16]{};
        Rml::Rectanglei        m_region{};
        int                    m_viewW          = 1;
        int                    m_viewH          = 1;
        bool                   m_scissorEnabled = false;
        bool                   m_clipOn         = false;
        MaskDraw               m_maskDraw       = MaskDraw::None;
        UINT                   m_stencilRef     = 0;
        UINT                   m_maskWriteRef   = 0;
        UINT                   m_stencilW       = 0;
        UINT                   m_stencilH       = 0;
        UINT                   m_stencilFailW   = 0;
        UINT                   m_stencilFailH   = 0;

        LayerTex                     m_layers[kLayerSlots]{};
        LayerTex                     m_post[2]{};
        LayerTex                     m_backdrop{};
        LayerTex                     m_mask{};
        ComPtr<ID3D12PipelineState>  m_psoFullComposite;
        ComPtr<ID3D12PipelineState>  m_psoFullCopy;
        ComPtr<ID3D12PipelineState>  m_psoFullBlur;
        ComPtr<ID3D12PipelineState>  m_psoFullCompositeClip;
        ComPtr<ID3D12PipelineState>  m_psoFullMask;
        ComPtr<ID3D12PipelineState>  m_psoFullColor;
        ComPtr<ID3D12PipelineState>  m_psoFullDrop;
        ComPtr<ID3D12PipelineState>  m_psoGradient;
        ComPtr<ID3D12PipelineState>  m_psoGradientClip;
        ComPtr<ID3D12DescriptorHeap> m_layerRtvHeap;
        ComPtr<ID3D12DescriptorHeap> m_layerSrvHeap;
        std::vector<FilterSlot>      m_filters;
        std::vector<ShaderSlot>      m_shaders;
        UINT                         m_layerRtvStride = 0;
        UINT                         m_layerSrvStride = 0;
        UINT                         m_layerW         = 0;
        UINT                         m_layerH         = 0;
        UINT                         m_layerFailW     = 0;
        UINT                         m_layerFailH     = 0;
        int                          m_layerCount     = 0;
        bool                         m_loggedLayerLimit  = false;
        bool                         m_loggedLayerSource = false;
        bool                         m_loggedShadow      = false;
        bool                         m_loggedShadowFail  = false;
        bool                         m_loggedBackdrop     = false;
        bool                         m_loggedBackdropFail = false;
        bool                         m_loggedMask         = false;
        bool                         m_loggedMaskFail     = false;
        bool                         m_loggedColor        = false;
        bool                         m_loggedColorCap     = false;
        bool                         m_loggedDrop         = false;
        bool                         m_loggedGradientCap     = false;
        bool                         m_loggedGradientBuf     = false;
        int                          m_gradientCompileLogs   = 0;
        bool                         m_loggedGradientDraw    = false;
    };

    // Placeholder loc table. The pause title is a long German string so the card can be checked for wrap.
    // A finished replacement returns 0. A positive count asks RmlUi to translate the result again.
    const char* lookupLocToken(const Rml::String& input)
    {
        if (input == "[PAUSE_TITLE]")
            return "UNTERBRECHUNG DER FLUGKAMERASIMULATION IM QUARANTAENEBEREICH";
        if (input == "[menu.title]")
            return "CRISPER";
        if (input == "[menu.tagline]")
            return "Edited to survive";
        if (input == "[menu.continue]")
            return "Continue";
        if (input == "[menu.new_game]")
            return "New Game";
        if (input == "[menu.settings]")
            return "Settings";
        if (input == "[menu.credits]")
            return "Credits";
        if (input == "[credits.file_tag]")
            return "SEQ 01";
        if (input == "[credits.title]")
            return "Credits";
        if (input == "[credits.subtitle]")
            return "DarkEngine6";
        if (input == "[credits.thanks]")
            return "Thank you";
        if (input == "[credits.thanks_sub]")
            return "Edited to survive";
        if (input == "[credits.paused]")
            return "Paused";
        if (input == "[credits.fast]")
            return "Fast";
        if (input == "[credits.sec.engine]")
            return "Engine";
        if (input == "[credits.sec.type]")
            return "Type";
        if (input == "[credits.sec.libraries]")
            return "Libraries";
        if (input == "[credits.role.project]")
            return "Project";
        if (input == "[credits.role.shell]")
            return "Play shell";
        if (input == "[credits.role.type]")
            return "Typefaces";
        if (input == "[credits.role.license]")
            return "License";
        if (input == "[hint.speed_up]")
            return "Speed up";
        if (input == "[hint.pause]")
            return "Pause";
        if (input == "[input.key.fast]")
            return "Space";
        if (input == "[input.key.pause]")
            return "Enter";
        if (input == "[input.pad.fast]")
            return "RB";
        if (input == "[input.pad.pause]")
            return "X";
        if (input == "[menu.quit]")
            return "Quit";
        if (input == "[menu.save.playtime]")
            return "Playtime";
        if (input == "[menu.save.saved]")
            return "Saved";
        if (input == "[menu.save.none]")
            return "No save data";
        if (input == "[menu.save.none_hint]")
            return "Start a new game";
        if (input == "[hint.select]")
            return "Select";
        if (input == "[hint.back]")
            return "Back";
        if (input == "[input.key.confirm]")
            return "Enter";
        if (input == "[input.key.back]")
            return "Esc";
        if (input == "[input.pad.confirm]")
            return "A";
        if (input == "[input.pad.back]")
            return "B";
        return nullptr;
    }

    class RmlSystem final : public Rml::SystemInterface
    {
    public:
        RmlSystem()
            : m_start(std::chrono::steady_clock::now())
        {
        }

        int TranslateString(Rml::String& translated, const Rml::String& input) override
        {
            if (const char* found = lookupLocToken(input))
            {
                translated = found;
                if (input == "[PAUSE_TITLE]" && !m_loggedPause)
                {
                    m_loggedPause = true;
                    DE_LOG_INFO("RmlUi loc: [PAUSE_TITLE] de");
                }
                return 0;
            }
            translated = input;
            return 0;
        }

        double GetElapsedTime() override
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - m_start).count();
        }

        void JoinPath(Rml::String& translated_path, const Rml::String& document_path, const Rml::String& path) override
        {
            if (path.empty() || isAbsolutePath(path))
            {
                translated_path = path;
                return;
            }
            std::string combined;
            const std::size_t slash = document_path.find_last_of("/\\");
            if (slash == Rml::String::npos)
                combined = path;
            else
            {
                combined.assign(document_path, 0, slash + 1);
                combined += path;
            }
            translated_path = normalizeContentPath(combined);
        }

        bool LogMessage(Rml::Log::Type type, const Rml::String& message) override
        {
            switch (type)
            {
            case Rml::Log::LT_ERROR:
            case Rml::Log::LT_ASSERT:
                DE_LOG_ERROR("RmlUi: {}", message);
                break;
            case Rml::Log::LT_WARNING:
                DE_LOG_WARN("RmlUi: {}", message);
                break;
            case Rml::Log::LT_DEBUG:
                DE_LOG_TRACE("RmlUi: {}", message);
                break;
            default:
                DE_LOG_INFO("RmlUi: {}", message);
                break;
            }
            return true;
        }

    private:
        std::chrono::steady_clock::time_point m_start;
        bool                                  m_loggedPause = false;
    };

    class RmlFiles final : public Rml::FileInterface
    {
    public:
        Rml::FileHandle Open(const Rml::String& path) override
        {
            const std::filesystem::path resolved = resolveRmlContentFile(path);
            if (resolved.empty())
            {
                DE_LOG_WARN("RmlUi: file not found: {}", path);
                return 0;
            }
            if (path.find("main_menu.rml") != Rml::String::npos || path.find("front.rml") != Rml::String::npos)
                DE_LOG_INFO("RmlUi open {} -> {}", path, resolved.string());
            std::FILE* file = nullptr;
            if (_wfopen_s(&file, resolved.wstring().c_str(), L"rb") != 0 || !file)
            {
                DE_LOG_WARN("RmlUi: could not open {}", path);
                return 0;
            }
            return static_cast<Rml::FileHandle>(reinterpret_cast<uintptr_t>(file));
        }

        void Close(Rml::FileHandle file) override
        {
            if (std::FILE* handle = filePointer(file))
                std::fclose(handle);
        }

        size_t Read(void* buffer, size_t size, Rml::FileHandle file) override
        {
            std::FILE* handle = filePointer(file);
            if (!handle || !buffer || size == 0)
                return 0;
            return std::fread(buffer, 1, size, handle);
        }

        bool Seek(Rml::FileHandle file, long offset, int origin) override
        {
            std::FILE* handle = filePointer(file);
            if (!handle)
                return false;
            return std::fseek(handle, offset, origin) == 0;
        }

        size_t Tell(Rml::FileHandle file) override
        {
            std::FILE* handle = filePointer(file);
            if (!handle)
                return 0;
            const long position = std::ftell(handle);
            if (position < 0)
                return 0;
            return static_cast<size_t>(position);
        }

    private:
        static std::FILE* filePointer(Rml::FileHandle file)
        {
            if (file == 0)
                return nullptr;
            return reinterpret_cast<std::FILE*>(static_cast<uintptr_t>(file));
        }
    };

    std::string entryId(Rml::Element* element)
    {
        for (int depth = 0; element && depth < 8; ++depth, element = element->GetParentNode())
        {
            if (!element->HasAttribute("data-id"))
                continue;
            const Rml::String id = element->GetAttribute<Rml::String>("data-id", Rml::String());
            if (!id.empty())
                return std::string(id);
        }
        return {};
    }

    struct FrontEvents
    {
        bool        loading    = false;
        bool        activate   = false;
        bool        cancel     = false;
        std::string hoverId;
        std::string focusId;
        std::string activateId;
        std::string selectedId;
    };

    class FrontListener final : public Rml::EventListener
    {
    public:
        FrontEvents* events = nullptr;

        void ProcessEvent(Rml::Event& event) override
        {
            if (!events || events->loading)
                return;
            const std::string id = entryId(event.GetTargetElement());
            if (id.empty())
                return;
            if (event == "click")
            {
                events->activate   = true;
                events->activateId = id;
            }
            else if (event == "mouseover")
                events->hoverId = id;
        }
    };

    struct SettingsEvents
    {
        bool  loading       = false;
        bool  back          = false;
        bool  cancel        = false;
        bool  volumeChanged = false;
        float masterVolume  = 1.0f;
    };

    void writeVolumeReadout(Rml::ElementDocument* document, float percent, int* shown)
    {
        if (!document)
            return;
        int text = static_cast<int>(percent + 0.5f);
        if (text < 0)
            text = 0;
        if (text > 100)
            text = 100;
        if (shown && *shown == text)
            return;
        if (shown)
            *shown = text;
        Rml::Element* readout = document->GetElementById("volume-value");
        if (!readout)
            return;
        char buf[8];
        std::snprintf(buf, sizeof(buf), "%d%%", text);
        readout->SetInnerRML(buf);
    }

    float readVolumePercent(Rml::Element* slider)
    {
        if (!slider)
            return 100.0f;
        const Rml::Variant* value = slider->GetAttribute("value");
        if (!value)
            return 100.0f;
        return value->Get(100.0f);
    }

    bool elementHasId(Rml::Element* element, const char* id)
    {
        for (int depth = 0; element && depth < 12; element = element->GetParentNode(), ++depth)
        {
            if (element->GetId() == id)
                return true;
        }
        return false;
    }

    class SettingsListener final : public Rml::EventListener
    {
    public:
        SettingsEvents*       events   = nullptr;
        Rml::ElementDocument* document = nullptr;
        bool*                 applying = nullptr;
        int*                  shown    = nullptr;

        void ProcessEvent(Rml::Event& event) override
        {
            if (!events || events->loading)
                return;
            if (applying && *applying)
                return;
            if (event == "click")
            {
                if (entryId(event.GetTargetElement()) == "back")
                    events->back = true;
                return;
            }
            if (event != "change" || !elementHasId(event.GetTargetElement(), "volume"))
                return;
            float percent = event.GetParameter<float>("value", -1.0f);
            if (percent < 0.0f)
                percent = readVolumePercent(document ? document->GetElementById("volume") : nullptr);
            if (percent < 0.0f)
                percent = 0.0f;
            if (percent > 100.0f)
                percent = 100.0f;
            events->volumeChanged = true;
            events->masterVolume  = percent / 100.0f;
            writeVolumeReadout(document, percent, shown);
        }
    };

    struct PauseEvents
    {
        bool        resume  = false;
        bool        step    = false;
        std::string hoverId;
    };

    class PauseListener final : public Rml::EventListener
    {
    public:
        PauseEvents* events = nullptr;

        void ProcessEvent(Rml::Event& event) override
        {
            if (!events)
                return;
            const std::string id = entryId(event.GetTargetElement());
            if (id != "resume" && id != "step")
                return;
            if (event == "click")
            {
                events->resume = id == "resume";
                events->step   = id == "step";
            }
            else if (event == "mouseover")
                events->hoverId = id;
        }
    };

    struct MenuSave
    {
        bool        exists = false;
        Rml::String sector_code;
        Rml::String sector_name;
        Rml::String playtime;
        Rml::String saved_at;
    };

    struct MenuBuild
    {
        Rml::String label;
        bool        dev = false;
    };

    struct MenuInput
    {
        bool gamepad = false;
    };

    struct CreditEntry
    {
        Rml::String              role;
        Rml::Vector<Rml::String> names;
    };

    struct CreditSection
    {
        Rml::String                code;
        Rml::String                title;
        bool                       compact = false;
        Rml::Vector<CreditEntry>   entries;
    };

    struct CreditScroll
    {
        float top      = 0.0f;
        float progress = 0.0f;
        int   section  = 0;
        bool  paused   = false;
        bool  fast     = false;
        bool  finished = false;
    };

    CreditEntry creditLine(const char* role, std::initializer_list<const char*> names)
    {
        CreditEntry entry;
        entry.role = role;
        entry.names.reserve(names.size());
        for (const char* name : names)
            entry.names.emplace_back(name);
        return entry;
    }

} // namespace

struct RmlUiHost::Impl
{
    RmlRender             render;
    RmlSystem             system;
    RmlFiles              files;
    FrontListener         listener;
    FrontEvents           events;
    SettingsListener      settingsListener;
    SettingsEvents        settingsEvents;
    PauseListener         pauseListener;
    PauseEvents           pauseEvents;
    struct HudModel
    {
        float       suspicion    = 0.0f;
        int         nearbyAlerts = 0;
        bool        hidden       = false;
        Rml::String prompt;
    };
    HudModel              hud;
    MenuSave              menuSave;
    MenuBuild             menuBuild;
    MenuInput             menuInput;
    MenuInput             creditInput;
    CreditScroll          creditScroll;
    Rml::Vector<CreditSection> creditSections;
    bool                  creditsCancel = false;
    float                 creditsMaxScroll = 0.0f;
    float                 creditsCutterY   = 0.0f;
    bool                  creditsCutterPlaced = false;
    Rml::Context*         context     = nullptr;
    Rml::ElementDocument* document    = nullptr;
    Rml::ElementDocument* settings    = nullptr;
    Rml::ElementDocument* credits     = nullptr;
    Rml::ElementDocument* pause       = nullptr;
    Rml::ElementDocument* stealth     = nullptr;
    Rml::ElementDocument* levels      = nullptr;
    std::string           frontPath;
    bool                  initialised     = false;
    bool                  frontFailed     = false;
    bool                  settingsFailed  = false;
    bool                  creditsFailed   = false;
    bool                  creditsModel    = false;
    bool                  pauseFailed     = false;
    bool                  stealthFailed   = false;
    bool                  armOpen         = false;
    bool                  armSettings     = false;
    bool                  armPause        = false;
    bool                  armStealth      = false;
    bool                  suppressCancel  = false;
    bool                  loadingOn       = false;
    bool                  applyingVolume  = false;
    float                 dpi             = 1.0f;
    int                   volumeShown     = -1;
    std::string           rowKey;
    std::string           titleShown;
    std::string           loadingShown;
    std::string           settingsKey;
    std::string           settingsTitle;
    std::string           actionFocusId;
    std::string           levelFocusId;
    DirectionRepeat       direction;
    AxisRepeat            volumeAxis;
    AxisRepeat            scrollAxis;
    RmlFrontMenu          lastFront;
    RmlSettingsMenu       lastSettings;
    bool                  hudModel     = false;
    bool                  menuModel    = false;
    bool                  levelsFailed = false;
    bool                  armLevels    = false;
    bool                  debugger     = false;
    bool                  watchStarted = false;
    std::filesystem::path watchRoot;
    std::vector<UiWatchFile> watchFiles;
};

namespace
{

    void forwardMenuKeys(Rml::Context* context, const Dark::Input& input, int mods)
    {
        const Dark::Key keys[] = { Dark::Key::Tab, Dark::Key::Enter, Dark::Key::Space };
        for (Dark::Key key : keys)
        {
            const Rml::Input::KeyIdentifier id = keyIdentifier(key);
            if (input.keyPressed(key))
                context->ProcessKeyDown(id, mods);
            if (input.keyReleased(key))
                context->ProcessKeyUp(id, mods);
        }
        if (input.buttonPressed(Dark::GamepadButton::A))
            context->ProcessKeyDown(Rml::Input::KI_RETURN, mods);
        if (input.buttonReleased(Dark::GamepadButton::A))
            context->ProcessKeyUp(Rml::Input::KI_RETURN, mods);
    }

    // Enter and gamepad A only. Space climbs the fly camera, so it stays out of this card.
    void forwardPauseKeys(Rml::Context* context, const Dark::Input& input, int mods, bool* ateAction)
    {
        if (!context)
            return;
        if (input.keyPressed(Dark::Key::Enter))
            context->ProcessKeyDown(Rml::Input::KI_RETURN, mods);
        if (input.keyReleased(Dark::Key::Enter))
            context->ProcessKeyUp(Rml::Input::KI_RETURN, mods);
        if (input.buttonPressed(Dark::GamepadButton::A))
        {
            context->ProcessKeyDown(Rml::Input::KI_RETURN, mods);
            if (ateAction)
                *ateAction = true;
        }
        if (input.buttonReleased(Dark::GamepadButton::A))
            context->ProcessKeyUp(Rml::Input::KI_RETURN, mods);
    }

    Rml::Element* findEntry(Rml::ElementDocument* document, const std::string& id)
    {
        if (!document || id.empty())
            return nullptr;
        Rml::ElementList buttons;
        document->GetElementsByTagName(buttons, "button");
        for (Rml::Element* element : buttons)
        {
            if (entryId(element) == id)
                return element;
        }
        return nullptr;
    }

    bool elementIsLevel(Rml::Element* element)
    {
        for (int depth = 0; element && depth < 8; element = element->GetParentNode(), ++depth)
        {
            if (element->IsClassSet("level"))
                return true;
        }
        return false;
    }

    Rml::Element* columnTarget(Rml::ElementDocument* document, bool level, const std::string& preferId)
    {
        if (Rml::Element* preferred = findEntry(document, preferId))
        {
            if (preferred->IsVisible() && preferred->IsClassSet("level") == level)
                return preferred;
        }
        Rml::ElementList buttons;
        document->GetElementsByTagName(buttons, "button");
        for (Rml::Element* button : buttons)
        {
            if (!button || !button->IsVisible())
                continue;
            if (button->IsClassSet("level") == level)
                return button;
        }
        return nullptr;
    }

    std::string rowFingerprint(const RmlFrontMenu& menu)
    {
        std::string out;
        for (const RmlFrontRow& row : menu.rows)
        {
            out.push_back(row.level ? 'L' : 'A');
            out.push_back('\n');
            out += row.id;
            out.push_back('\n');
            out += row.title;
            out.push_back('\n');
            out += row.subtitle;
            out.push_back('\n');
        }
        return out;
    }

    void clearChildren(Rml::Element* parent)
    {
        if (!parent)
            return;
        while (parent->HasChildNodes())
        {
            Rml::Element* child = parent->GetChild(0);
            if (!child)
                break;
            parent->RemoveChild(child);
        }
    }

    std::string focusKeyIn(Rml::Context* context, Rml::ElementDocument* document)
    {
        if (!context || !document)
            return {};
        Rml::Element* focused = context->GetFocusElement();
        if (!focused || focused->GetOwnerDocument() != document)
            return {};
        std::string id(focused->GetId());
        if (!id.empty())
            return id;
        return entryId(focused);
    }

    void focusKeyOn(Rml::ElementDocument* document, const std::string& key)
    {
        if (!document || key.empty())
            return;
        if (Rml::Element* element = document->GetElementById(key))
        {
            element->Focus(true);
            return;
        }
        if (Rml::Element* element = findEntry(document, key))
            element->Focus(true);
    }

} // namespace

void RmlUiHost::dirtyMenuVariable(const char* name)
    {
        if (!m_impl->context || !m_impl->menuModel || !name)
            return;
        Rml::DataModelConstructor ctor = m_impl->context->GetDataModel("main_menu");
        if (!ctor)
            return;
        ctor.GetModelHandle().DirtyVariable(name);
    }

static void splitSector(const std::string& subtitle, Rml::String& code, Rml::String& name)
    {
        const std::string sep = " - ";
        const size_t      pos = subtitle.find(sep);
        if (pos == std::string::npos)
        {
            code = "SECTOR";
            name = subtitle.empty() ? Rml::String("QUARANTINE PERIMETER") : Rml::String(subtitle);
            return;
        }
        code = subtitle.substr(0, pos);
        name = subtitle.substr(pos + sep.size());
    }

void RmlUiHost::fillMainMenuModel(const RmlFrontMenu& menu)
    {
        if (!m_impl->menuModel)
            return;
        const RmlFrontRow* continueRow = nullptr;
        for (const RmlFrontRow& row : menu.rows)
        {
            if (!row.level && row.id == "continue")
                continueRow = &row;
        }
        MenuSave next;
        next.exists = continueRow != nullptr;
        if (continueRow)
            splitSector(continueRow->subtitle, next.sector_code, next.sector_name);
        next.playtime = "\u2014";
        next.saved_at = "\u2014";
        if (next.exists == m_impl->menuSave.exists && next.sector_code == m_impl->menuSave.sector_code && next.sector_name == m_impl->menuSave.sector_name
            && next.playtime == m_impl->menuSave.playtime && next.saved_at == m_impl->menuSave.saved_at)
            return;
        m_impl->menuSave = std::move(next);
        dirtyMenuVariable("save");
    }

bool RmlUiHost::bindMainMenuModel()
    {
        if (!m_impl->context || m_impl->menuModel)
            return m_impl->menuModel;
        Rml::DataModelConstructor ctor = m_impl->context->CreateDataModel("main_menu");
        if (!ctor)
        {
            DE_LOG_WARN("RmlUi: main menu data model failed");
            return false;
        }
        bool ok = true;
        if (auto save = ctor.RegisterStruct<MenuSave>())
        {
            ok = save.RegisterMember("exists", &MenuSave::exists) && save.RegisterMember("sector_code", &MenuSave::sector_code)
                && save.RegisterMember("sector_name", &MenuSave::sector_name) && save.RegisterMember("playtime", &MenuSave::playtime)
                && save.RegisterMember("saved_at", &MenuSave::saved_at) && ok;
        }
        else
            ok = false;
        if (auto build = ctor.RegisterStruct<MenuBuild>())
        {
            ok = build.RegisterMember("label", &MenuBuild::label) && build.RegisterMember("dev", &MenuBuild::dev) && ok;
        }
        else
            ok = false;
        if (auto input = ctor.RegisterStruct<MenuInput>())
            ok = input.RegisterMember("gamepad", &MenuInput::gamepad) && ok;
        else
            ok = false;
        ok = ctor.Bind("save", &m_impl->menuSave) && ctor.Bind("build", &m_impl->menuBuild) && ctor.Bind("input", &m_impl->menuInput) && ok;
        FrontEvents* events = &m_impl->events;
        ok = ctor.BindEventCallback("menu_action", [events](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& args) {
            if (!events || events->loading || args.empty())
                return;
            const Rml::String name = args[0].Get<Rml::String>();
            if (name.empty())
                return;
            events->activate   = true;
            events->activateId = std::string(name);
        }) && ok;
        ok = ctor.BindEventCallback("menu_hover", [](Rml::DataModelHandle, Rml::Event& event, const Rml::VariantList&) {
            if (Rml::Element* element = event.GetCurrentElement())
                element->Focus(true);
        }) && ok;
        ok = ctor.BindEventCallback("menu_key", [](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {}) && ok;
        if (!ok)
        {
            DE_LOG_WARN("RmlUi: main menu data bind failed");
            return false;
        }
        m_impl->menuBuild.label = "DarkEngine6";
#ifndef NDEBUG
        m_impl->menuBuild.dev = true;
#endif
        m_impl->menuModel = true;
        dirtyMenuVariable("build");
        return true;
    }

void RmlUiHost::hideLevelList()
{
    if (!m_impl->levels || !m_impl->levels->IsVisible())
        return;
    m_impl->levels->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
    m_impl->levels->Hide();
    m_impl->armLevels = false;
}

void RmlUiHost::ensureLevelList()
    {
        if (!m_impl->context || m_impl->levels || m_impl->levelsFailed)
            return;
        m_impl->levels = m_impl->context->LoadDocument("ui/menus/debug_levels.rml");
        if (!m_impl->levels)
        {
            m_impl->levelsFailed = true;
            DE_LOG_WARN("RmlUi: level list failed to load (ui/menus/debug_levels.rml)");
            return;
        }
        m_impl->levels->AddEventListener("click", &m_impl->listener);
        m_impl->levels->AddEventListener("mouseover", &m_impl->listener);
        DE_LOG_INFO("RmlUi level list ready");
    }

void RmlUiHost::focusFirstLevel()
    {
        if (!m_impl->levels)
            return;
        Rml::Element* target = nullptr;
        if (!m_impl->levelFocusId.empty())
            target = findEntry(m_impl->levels, m_impl->levelFocusId);
        if (!target)
        {
            Rml::ElementList buttons;
            m_impl->levels->GetElementsByTagName(buttons, "button");
            if (!buttons.empty())
                target = buttons[0];
        }
        if (!target)
            return;
        target->Focus(true);
        target->ScrollIntoView(Rml::ScrollAlignment::Adaptive);
    }

void RmlUiHost::noteMenuDevice(const Dark::Input& input, bool mouseMoved)
    {
        if (!m_impl->menuModel && !m_impl->creditsModel)
            return;
        const Dark::GamepadButton pads[] = {
            Dark::GamepadButton::A,     Dark::GamepadButton::B,          Dark::GamepadButton::X,           Dark::GamepadButton::Y,
            Dark::GamepadButton::DPadUp, Dark::GamepadButton::DPadDown,  Dark::GamepadButton::DPadLeft,    Dark::GamepadButton::DPadRight,
            Dark::GamepadButton::Start, Dark::GamepadButton::Back,       Dark::GamepadButton::LeftShoulder, Dark::GamepadButton::RightShoulder,
        };
        bool pad = false;
        bool padEdge = false;
        for (Dark::GamepadButton button : pads)
        {
            if (input.buttonDown(button))
                pad = true;
            if (input.buttonPressed(button))
                padEdge = true;
        }
        const float x = input.axis(Dark::GamepadAxis::LeftX);
        const float y = input.axis(Dark::GamepadAxis::LeftY);
        const float ax = x < 0.0f ? -x : x;
        const float ay = y < 0.0f ? -y : y;
        if (ax >= kStickThreshold || ay >= kStickThreshold)
            pad = true;
        bool desk = mouseMoved || input.mouseDown(Dark::MouseButton::Left) || input.mouseDown(Dark::MouseButton::Right);
        const Dark::Key keys[] = { Dark::Key::Left, Dark::Key::Right, Dark::Key::Up, Dark::Key::Down, Dark::Key::W, Dark::Key::A, Dark::Key::S,
            Dark::Key::D, Dark::Key::Enter, Dark::Key::Space, Dark::Key::Escape, Dark::Key::Tab };
        for (Dark::Key key : keys)
        {
            if (input.keyDown(key))
                desk = true;
        }
        bool next = m_impl->menuInput.gamepad;
        if (pad && !desk)
            next = true;
        else if (desk && !pad)
            next = false;
        else if (pad && desk)
            next = padEdge || !mouseMoved;
        const bool sameMenu = !m_impl->menuModel || next == m_impl->menuInput.gamepad;
        const bool sameCredit = !m_impl->creditsModel || next == m_impl->creditInput.gamepad;
        if (sameMenu && sameCredit)
            return;
        if (m_impl->menuModel && m_impl->menuInput.gamepad != next)
        {
            m_impl->menuInput.gamepad = next;
            dirtyMenuVariable("input");
        }
        if (m_impl->creditsModel && m_impl->creditInput.gamepad != next)
        {
            m_impl->creditInput.gamepad = next;
            dirtyCreditsVariable("input");
        }
}

void RmlUiHost::focusFrontSelection()
{
    if (!m_impl || !m_impl->document)
        return;
    if (Rml::Element* selected = findEntry(m_impl->document, m_impl->events.selectedId))
    {
        selected->Focus(true);
        return;
    }
    Rml::ElementList buttons;
    m_impl->document->GetElementsByTagName(buttons, "button");
    if (!buttons.empty() && buttons[0])
        buttons[0]->Focus(true);
}

void RmlUiHost::setFrontOpen(bool open)
{
    if (!m_impl || !m_impl->document)
        return;
    if (Rml::Element* stage = m_impl->document->GetElementById("stage"))
        stage->SetClass("open", open);
}

void RmlUiHost::rebuildFront(const RmlFrontMenu& menu)
{
    if (!m_impl || !m_impl->document)
        return;
    fillMainMenuModel(menu);
    Rml::Element* actions = m_impl->document->GetElementById("actions");
    Rml::Element* levels  = actions ? m_impl->document->GetElementById("level-list") : nullptr;
    Rml::Element* column  = actions ? m_impl->document->GetElementById("levels") : nullptr;
    if (!actions)
    {
        bool anyLevel = false;
        for (const RmlFrontRow& row : menu.rows)
        {
            if (row.level)
                anyLevel = true;
        }
        if (!anyLevel)
        {
            hideLevelList();
            if (m_impl->levels)
                clearChildren(m_impl->levels->GetElementById("level-list"));
            return;
        }
        ensureLevelList();
        if (!m_impl->levels)
            return;
        Rml::Element* list = m_impl->levels->GetElementById("level-list");
        clearChildren(list);
        for (const RmlFrontRow& row : menu.rows)
        {
            if (!row.level || !list)
                continue;
            Rml::ElementPtr button = m_impl->levels->CreateElement("button");
            if (!button)
                continue;
            button->SetClass("level", true);
            button->SetAttribute("data-id", row.id);
            button->SetInnerRML(escapeRml(row.title.empty() ? row.id : row.title));
            list->AppendChild(std::move(button));
        }
        return;
    }
    clearChildren(actions);
    clearChildren(levels);
    bool anyLevel = false;
    for (const RmlFrontRow& row : menu.rows)
    {
        Rml::Element* parent = row.level ? levels : actions;
        if (!parent)
            continue;
        if (row.level)
            anyLevel = true;
        Rml::ElementPtr button = m_impl->document->CreateElement("button");
        if (!button)
            continue;
        button->SetClass("row", true);
        if (row.level)
            button->SetClass("level", true);
        button->SetAttribute("data-id", row.id);
        if (row.subtitle.empty())
            button->SetInnerRML(escapeRml(row.title));
        else
        {
            const std::string inner = std::string("<div class=\"label\">") + escapeRml(row.title) + "</div><div class=\"sub\">" + escapeRml(row.subtitle) + "</div>";
            button->SetInnerRML(inner);
        }
        parent->AppendChild(std::move(button));
    }
    if (column)
        column->SetClass("hidden", !anyLevel);
}

void RmlUiHost::rememberFrontFocus()
{
    if (!m_impl || !m_impl->context)
        return;
    Rml::Element* focused = m_impl->context->GetFocusElement();
    const std::string id = entryId(focused);
    if (id.empty())
        return;
    if (elementIsLevel(focused))
        m_impl->levelFocusId = id;
    else
        m_impl->actionFocusId = id;
}

void RmlUiHost::switchFrontColumn(int key)
{
    if (!m_impl || !m_impl->document || !m_impl->context)
        return;
    if (key != Rml::Input::KI_LEFT && key != Rml::Input::KI_RIGHT)
        return;
    if (!m_impl->document->GetElementById("actions"))
    {
        const bool open = m_impl->levels && m_impl->levels->IsVisible();
        if (key == Rml::Input::KI_RIGHT && !open && m_impl->levels)
        {
            Rml::Element* list = m_impl->levels->GetElementById("level-list");
            if (!list || !list->HasChildNodes())
                return;
            m_impl->levels->Show(Rml::ModalFlag::Modal, Rml::FocusFlag::None, Rml::ScrollFlag::None);
            m_impl->armLevels = true;
        }
        else if (key == Rml::Input::KI_LEFT && open)
        {
            hideLevelList();
            focusFrontSelection();
        }
        return;
    }
    rememberFrontFocus();
    const bool onLevel = elementIsLevel(m_impl->context->GetFocusElement());
    Rml::Element* target = nullptr;
    if (key == Rml::Input::KI_RIGHT && !onLevel)
        target = columnTarget(m_impl->document, true, m_impl->levelFocusId);
    else if (key == Rml::Input::KI_LEFT && onLevel)
        target = columnTarget(m_impl->document, false, m_impl->actionFocusId);
    if (!target || !target->Focus(true))
        return;
    target->ScrollIntoView(Rml::ScrollAlignment::Adaptive);
}

namespace
{

    void setDocumentClass(Rml::ElementDocument* document, const char* name, bool on)
    {
        if (!document || !name)
            return;
        Rml::ElementList bodies;
        document->GetElementsByTagName(bodies, "body");
        if (!bodies.empty() && bodies[0])
            bodies[0]->SetClass(name, on);
    }

    std::string settingsFingerprint(const RmlSettingsMenu& menu)
    {
        std::string out = menu.controlsLoaded ? "1\n" : "0\n";
        auto        append = [&](const std::vector<RmlControlRow>& rows, char tag) {
            for (const RmlControlRow& row : rows)
            {
                out.push_back(tag);
                out.push_back('\n');
                out += row.keys;
                out.push_back('\n');
                out += row.what;
                out.push_back('\n');
            }
        };
        append(menu.game, 'G');
        append(menu.engine, 'E');
        return out;
    }

    void fillControlList(Rml::ElementDocument* document, Rml::Element* parent, const std::vector<RmlControlRow>& rows)
    {
        clearChildren(parent);
        if (!document || !parent)
            return;
        for (const RmlControlRow& row : rows)
        {
            Rml::ElementPtr block = document->CreateElement("div");
            if (!block)
                continue;
            block->SetClass("control", true);
            const std::string inner = std::string("<div class=\"keys\">") + escapeRml(row.keys) + "</div><div class=\"what\">" + escapeRml(row.what) + "</div>";
            block->SetInnerRML(inner);
            parent->AppendChild(std::move(block));
        }
    }

} // namespace

void RmlUiHost::loadSettings()
{
    if (!m_impl || !m_impl->context || m_impl->settings || m_impl->settingsFailed)
        return;
    m_impl->settingsListener.events   = &m_impl->settingsEvents;
    m_impl->settingsListener.applying = &m_impl->applyingVolume;
    m_impl->settingsListener.shown    = &m_impl->volumeShown;
    m_impl->settings                  = m_impl->context->LoadDocument("ui/menus/settings.rml");
    if (!m_impl->settings)
    {
        m_impl->settingsFailed = true;
        DE_LOG_WARN("RmlUi: settings document failed to load (ui/menus/settings.rml)");
        return;
    }
    m_impl->settingsListener.document = m_impl->settings;
    m_impl->settings->AddEventListener("click", &m_impl->settingsListener);
    m_impl->settings->AddEventListener("change", &m_impl->settingsListener);
    DE_LOG_INFO("RmlUi settings menu ready");
}

void RmlUiHost::dirtyCreditsVariable(const char* name)
{
    if (!m_impl || !m_impl->context || !m_impl->creditsModel || !name)
        return;
    Rml::DataModelConstructor ctor = m_impl->context->GetDataModel("credits");
    if (!ctor)
        return;
    ctor.GetModelHandle().DirtyVariable(name);
}

void RmlUiHost::resetCreditsScroll()
{
    m_impl->creditScroll.top      = 0.0f;
    m_impl->creditScroll.progress = 0.0f;
    m_impl->creditScroll.section  = 0;
    m_impl->creditScroll.paused   = false;
    m_impl->creditScroll.fast     = false;
    m_impl->creditScroll.finished = false;
    m_impl->creditsMaxScroll      = 0.0f;
    m_impl->creditsCutterY        = 0.0f;
    m_impl->creditsCutterPlaced   = false;
    dirtyCreditsVariable("scroll");
}

bool RmlUiHost::bindCreditsModel()
{
    if (!m_impl || !m_impl->context || m_impl->creditsModel)
        return m_impl && m_impl->creditsModel;
    Rml::DataModelConstructor ctor = m_impl->context->CreateDataModel("credits");
    if (!ctor)
    {
        DE_LOG_WARN("RmlUi: credits data model failed");
        return false;
    }

    bool ok = ctor.RegisterArray<Rml::Vector<Rml::String>>();
    if (auto entry = ctor.RegisterStruct<CreditEntry>())
    {
        ok = entry.RegisterMember("role", &CreditEntry::role) && entry.RegisterMember("names", &CreditEntry::names) && ok;
    }
    else
        ok = false;
    ok = ctor.RegisterArray<Rml::Vector<CreditEntry>>() && ok;
    if (auto section = ctor.RegisterStruct<CreditSection>())
    {
        ok = section.RegisterMember("code", &CreditSection::code) && section.RegisterMember("title", &CreditSection::title)
            && section.RegisterMember("compact", &CreditSection::compact) && section.RegisterMember("entries", &CreditSection::entries) && ok;
    }
    else
        ok = false;
    ok = ctor.RegisterArray<Rml::Vector<CreditSection>>() && ok;
    if (auto scroll = ctor.RegisterStruct<CreditScroll>())
    {
        ok = scroll.RegisterMember("top", &CreditScroll::top) && scroll.RegisterMember("progress", &CreditScroll::progress)
            && scroll.RegisterMember("section", &CreditScroll::section) && scroll.RegisterMember("paused", &CreditScroll::paused)
            && scroll.RegisterMember("fast", &CreditScroll::fast) && scroll.RegisterMember("finished", &CreditScroll::finished) && ok;
    }
    else
        ok = false;

    // MenuInput is already registered on the main menu model. Types are context-wide.
    ok = ctor.Bind("sections", &m_impl->creditSections) && ctor.Bind("scroll", &m_impl->creditScroll) && ctor.Bind("input", &m_impl->creditInput) && ok;
    ok = ctor.BindEventCallback("credits_keydown", [](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {}) && ok;
    ok = ctor.BindEventCallback("credits_keyup", [](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {}) && ok;
    if (!ok)
    {
        DE_LOG_WARN("RmlUi: credits data bind failed");
        return false;
    }

    m_impl->creditSections.clear();
    CreditSection engine;
    engine.code  = "L01";
    engine.title = "[credits.sec.engine]";
    engine.entries.push_back(creditLine("[credits.role.project]", { "DarkEngine6" }));
    engine.entries.push_back(creditLine("[credits.role.shell]", { "Sandbox" }));
    m_impl->creditSections.push_back(std::move(engine));

    CreditSection type;
    type.code  = "L02";
    type.title = "[credits.sec.type]";
    type.entries.push_back(creditLine("[credits.role.type]", { "Barlow", "Barlow Condensed", "Roboto" }));
    type.entries.push_back(creditLine("[credits.role.license]", { "SIL Open Font License 1.1", "Apache License 2.0" }));
    m_impl->creditSections.push_back(std::move(type));

    CreditSection libraries;
    libraries.code    = "L03";
    libraries.title   = "[credits.sec.libraries]";
    libraries.compact = true;
    libraries.entries.push_back(creditLine("RmlUi", { "6.3", "MIT" }));
    libraries.entries.push_back(creditLine("Dear ImGui", { "1.91.8 docking", "MIT" }));
    libraries.entries.push_back(creditLine("FreeType", { "2.13.3", "FreeType License" }));
    libraries.entries.push_back(creditLine("Box3D", { "0.1.0", "MIT" }));
    libraries.entries.push_back(creditLine("Box2D", { "3.2.0", "MIT" }));
    libraries.entries.push_back(creditLine("cgltf", { "1.14", "MIT" }));
    libraries.entries.push_back(creditLine("nlohmann/json", { "3.12.0", "MIT" }));
    libraries.entries.push_back(creditLine("D3D12 Memory Allocator", { "3.3.0", "MIT" }));
    libraries.entries.push_back(creditLine("DirectX 12 Agility SDK", { "1.620.2" }));
    libraries.entries.push_back(creditLine("DXC", { "1.9.2609.5" }));
    m_impl->creditSections.push_back(std::move(libraries));

    m_impl->creditsModel = true;
    dirtyCreditsVariable("sections");
    dirtyCreditsVariable("scroll");
    dirtyCreditsVariable("input");
    return true;
}

void RmlUiHost::loadCredits()
{
    if (!m_impl || !m_impl->context || m_impl->credits || m_impl->creditsFailed)
        return;
    if (!m_impl->creditsModel && !bindCreditsModel())
    {
        m_impl->creditsFailed = true;
        return;
    }
    m_impl->credits = m_impl->context->LoadDocument("ui/menus/credits.rml");
    if (!m_impl->credits)
    {
        m_impl->creditsFailed = true;
        DE_LOG_WARN("RmlUi: credits document failed to load (ui/menus/credits.rml)");
        return;
    }
    DE_LOG_INFO("RmlUi credits ready");
}

void RmlUiHost::tickCredits(const Dark::Input& input, float dt, bool allowWheel)
{
    if (!m_impl->credits || !m_impl->credits->IsVisible() || !m_impl->creditsModel)
        return;

    CreditScroll& scroll    = m_impl->creditScroll;
    const bool    wasPaused = scroll.paused;
    const bool    fast      = input.keyDown(Dark::Key::Space) || input.buttonDown(Dark::GamepadButton::RightShoulder);
    if (input.keyPressed(Dark::Key::Enter) || input.buttonPressed(Dark::GamepadButton::X))
        scroll.paused = !scroll.paused;

    float top = scroll.top;
    if (!scroll.paused && !scroll.finished)
        top -= (fast ? 160.0f : 36.0f) * dt;
    if (allowWheel)
        top += input.mouseWheel() * 70.0f;

    const float maxScroll = m_impl->creditsMaxScroll;
    if (top > 0.0f)
        top = 0.0f;
    if (maxScroll > 0.0f && top < -maxScroll)
        top = -maxScroll;

    bool finished = scroll.finished;
    if (maxScroll <= 1.0f)
        finished = false;
    else if (top <= -maxScroll + 0.5f)
        finished = true;
    else if (top > -maxScroll + 1.0f)
        finished = false;

    float progress = 0.0f;
    if (maxScroll > 1.0f)
        progress = -top / maxScroll;
    if (progress < 0.0f)
        progress = 0.0f;
    if (progress > 1.0f)
        progress = 1.0f;

    const bool changed = fast != scroll.fast || finished != scroll.finished || top != scroll.top || progress != scroll.progress || scroll.paused != wasPaused;
    scroll.fast      = fast;
    scroll.finished  = finished;
    scroll.top       = top;
    scroll.progress  = progress;
    if (changed)
        dirtyCreditsVariable("scroll");
}

void RmlUiHost::placeCreditsCutter()
{
    if (!m_impl->credits)
        return;
    Rml::Element* ladder = m_impl->credits->GetElementById("ladder");
    Rml::Element* index  = m_impl->credits->GetElementById("index");
    Rml::Element* cutter = m_impl->credits->GetElementById("cutter");
    if (!ladder || !index || !cutter)
        return;

    const float ladderY = ladder->GetAbsoluteOffset(Rml::BoxArea::Border).y;
    int         seen    = 0;
    Rml::Element* item  = nullptr;
    const int count = index->GetNumChildren();
    for (int i = 0; i < count; ++i)
    {
        Rml::Element* child = index->GetChild(i);
        if (!child || !child->IsClassSet("ix") || child->GetAttribute("data-for"))
            continue;
        if (seen == m_impl->creditScroll.section)
        {
            item = child;
            break;
        }
        ++seen;
    }
    if (!item)
        return;

    const float center = item->GetAbsoluteOffset(Rml::BoxArea::Border).y - ladderY + item->GetOffsetHeight() * 0.5f;
    if (!m_impl->creditsCutterPlaced)
    {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.2fpx", static_cast<double>(center));
        cutter->SetProperty("top", buf);
        m_impl->creditsCutterPlaced = true;
        m_impl->creditsCutterY      = center;
        return;
    }
    const float delta = center - m_impl->creditsCutterY;
    if ((delta < 0.0f ? -delta : delta) <= 0.5f)
        return;
    cutter->Animate("top", Rml::Property(center, Rml::Unit::PX), 0.34f, Rml::Tween(Rml::Tween::Cubic, Rml::Tween::Out), 1, false);
    m_impl->creditsCutterY = center;
}

void RmlUiHost::measureCredits()
{
    if (!m_impl->credits || !m_impl->credits->IsVisible())
        return;
    Rml::Element* content  = m_impl->credits->GetElementById("credits-content");
    Rml::Element* viewport = m_impl->credits->GetElementById("viewport");
    if (!content || !viewport)
        return;

    const float dpi = m_impl->dpi > 0.1f ? m_impl->dpi : 1.0f;
    float       span = (content->GetOffsetHeight() - viewport->GetOffsetHeight()) / dpi;
    if (span < 0.0f)
        span = 0.0f;
    m_impl->creditsMaxScroll = span;

    const float mark = viewport->GetAbsoluteOffset(Rml::BoxArea::Border).y + viewport->GetOffsetHeight() * 0.42f;
    int         section = 0;
    int         seen    = 0;
    const int   count   = content->GetNumChildren();
    for (int i = 0; i < count; ++i)
    {
        Rml::Element* child = content->GetChild(i);
        if (!child || !child->IsClassSet("sec") || child->GetAttribute("data-for"))
            continue;
        if (child->GetAbsoluteOffset(Rml::BoxArea::Border).y <= mark)
            section = seen;
        ++seen;
    }
    if (seen > 0 && section >= seen)
        section = seen - 1;
    if (section != m_impl->creditScroll.section)
    {
        m_impl->creditScroll.section = section;
        dirtyCreditsVariable("scroll");
    }
    placeCreditsCutter();
}

void RmlUiHost::loadPause()
{
    if (!m_impl || !m_impl->context || m_impl->pause || m_impl->pauseFailed)
        return;
    m_impl->pauseListener.events = &m_impl->pauseEvents;
    m_impl->pause                = m_impl->context->LoadDocument("ui/menus/pause.rml");
    if (!m_impl->pause)
    {
        m_impl->pauseFailed = true;
        DE_LOG_WARN("RmlUi: pause document failed to load (ui/menus/pause.rml)");
        return;
    }
    m_impl->pause->AddEventListener("click", &m_impl->pauseListener);
    m_impl->pause->AddEventListener("mouseover", &m_impl->pauseListener);
    DE_LOG_INFO("RmlUi pause menu ready");
}

void RmlUiHost::loadStealth()
{
    if (!m_impl || !m_impl->context || m_impl->stealth || m_impl->stealthFailed)
        return;
    Rml::DataModelConstructor ctor = m_impl->context->CreateDataModel("hud");
    if (!ctor)
    {
        m_impl->stealthFailed = true;
        DE_LOG_WARN("RmlUi: stealth hud data model failed");
        return;
    }
    ctor.RegisterTransformFunc("percent", [](const Rml::VariantList& arguments) -> Rml::Variant {
        if (arguments.empty())
            return {};
        float value = arguments[0].Get<float>(0.0f);
        if (value < 0.0f)
            value = 0.0f;
        if (value > 1.0f)
            value = 1.0f;
        const int pct = static_cast<int>(value * 100.0f + 0.5f);
        char      buf[8];
        std::snprintf(buf, sizeof(buf), "%d%%", pct);
        return Rml::Variant(Rml::String(buf));
    });
    const bool bound = ctor.Bind("suspicion", &m_impl->hud.suspicion) && ctor.Bind("nearby_alerts", &m_impl->hud.nearbyAlerts)
        && ctor.Bind("hidden", &m_impl->hud.hidden) && ctor.Bind("prompt", &m_impl->hud.prompt);
    if (!bound)
    {
        m_impl->stealthFailed = true;
        DE_LOG_WARN("RmlUi: stealth hud data bind failed");
        return;
    }
    m_impl->hudModel = true;
    m_impl->stealth = m_impl->context->LoadDocument("ui/hud/stealth.rml");
    if (!m_impl->stealth)
    {
        m_impl->stealthFailed = true;
        DE_LOG_WARN("RmlUi: stealth hud document failed to load (ui/hud/stealth.rml)");
        return;
    }
    DE_LOG_INFO("RmlUi stealth hud ready");
}

void RmlUiHost::dirtyStealth()
{
    if (!m_impl || !m_impl->context)
        return;
    Rml::DataModelConstructor ctor = m_impl->context->GetDataModel("hud");
    if (!ctor)
        return;
    Rml::DataModelHandle handle = ctor.GetModelHandle();
    handle.DirtyVariable("suspicion");
    handle.DirtyVariable("nearby_alerts");
    handle.DirtyVariable("hidden");
    handle.DirtyVariable("prompt");
}

void RmlUiHost::setStealthOpen(bool open)
{
    if (!m_impl || !m_impl->stealth)
        return;
    if (Rml::Element* hud = m_impl->stealth->GetElementById("hud"))
        hud->SetClass("open", open);
}

void RmlUiHost::setPauseOpen(bool open)
{
    if (!m_impl || !m_impl->pause)
        return;
    if (Rml::Element* stage = m_impl->pause->GetElementById("stage"))
        stage->SetClass("open", open);
}

void RmlUiHost::setSettingsOpen(bool open)
{
    if (!m_impl || !m_impl->settings)
        return;
    if (Rml::Element* stage = m_impl->settings->GetElementById("stage"))
        stage->SetClass("open", open);
}

void RmlUiHost::rebuildSettings(const RmlSettingsMenu& menu)
{
    if (!m_impl || !m_impl->settings)
        return;
    fillControlList(m_impl->settings, m_impl->settings->GetElementById("game-list"), menu.game);
    fillControlList(m_impl->settings, m_impl->settings->GetElementById("engine-list"), menu.engine);
}

void RmlUiHost::stepSettingsVolume(float deltaPercent)
{
    if (!m_impl || !m_impl->settings)
        return;
    Rml::Element* slider = m_impl->settings->GetElementById("volume");
    if (!slider)
        return;
    float percent = readVolumePercent(slider) + deltaPercent;
    if (percent < 0.0f)
        percent = 0.0f;
    if (percent > 100.0f)
        percent = 100.0f;
    slider->SetAttribute("value", percent);
}

void RmlUiHost::updateSettingsInput(Dark::Input& input, float dt)
{
    if (!m_impl || !m_impl->context || !m_impl->settings)
        return;
    const Rml::Input::KeyIdentifier desired = menuDirection(input);
    int                             volumeDir = 0;
    int                             scrollDir = 0;
    if (desired == Rml::Input::KI_LEFT)
        volumeDir = -1;
    else if (desired == Rml::Input::KI_RIGHT)
        volumeDir = 1;
    else if (desired == Rml::Input::KI_UP)
        scrollDir = -1;
    else if (desired == Rml::Input::KI_DOWN)
        scrollDir = 1;

    if (volumeDir != 0)
        m_impl->scrollAxis.clear();
    else
        m_impl->volumeAxis.clear();

    if (m_impl->volumeAxis.fire(volumeDir, dt))
        stepSettingsVolume(volumeDir < 0 ? -5.0f : 5.0f);
    if (!m_impl->scrollAxis.fire(scrollDir, dt))
        return;

    Rml::Element* list  = m_impl->settings->GetElementById("game-list");
    Rml::Element* hover = m_impl->context->GetHoverElement();
    for (int depth = 0; hover && depth < 12; hover = hover->GetParentNode(), ++depth)
    {
        const Rml::String& id = hover->GetId();
        if (id == "engine-list" || id == "game-list")
        {
            list = hover;
            break;
        }
    }
    if (!list)
        return;
    const float line  = 22.0f * (m_impl->dpi > 0.1f ? m_impl->dpi : 1.0f);
    const float delta = (scrollDir < 0 ? -3.0f : 3.0f) * line;
    list->SetScrollTop(list->GetScrollTop() + delta);
}

RmlUiHost::~RmlUiHost()
{
    if (m_ready || m_impl)
        DE_LOG_ERROR("RmlUiHost destroyed without shutdown(Renderer&)");
    delete m_impl;
    m_impl = nullptr;
}

bool RmlUiHost::init(Dark::Renderer& renderer)
{
    if (m_ready || m_impl)
        shutdown(renderer);
    if (!renderer.device())
    {
        DE_LOG_ERROR(Dark::LogCategory::Render, "RmlUi: renderer has no device");
        return false;
    }

    m_impl = new Impl;
    m_impl->listener.events = &m_impl->events;
    m_impl->render.setRenderer(&renderer);
    if (!m_impl->render.createPipeline(renderer))
    {
        delete m_impl;
        m_impl = nullptr;
        return false;
    }

    Rml::SetRenderInterface(&m_impl->render);
    Rml::SetSystemInterface(&m_impl->system);
    Rml::SetFileInterface(&m_impl->files);
    if (!Rml::Initialise())
    {
        DE_LOG_ERROR("RmlUi: Initialise failed");
        m_impl->render.releaseGpu(renderer);
        delete m_impl;
        m_impl = nullptr;
        return false;
    }
    m_impl->initialised = true;

    const std::string version = Rml::GetVersion();
    DE_LOG_INFO("RmlUi {}", version);
    if (version.rfind("6.3", 0) != 0)
        DE_LOG_ERROR("RmlUi version {} is not 6.3", version);

    const int w = renderer.width() > 0 ? static_cast<int>(renderer.width()) : 1;
    const int h = renderer.height() > 0 ? static_cast<int>(renderer.height()) : 1;
    m_impl->context = Rml::CreateContext("player", Rml::Vector2i(w, h));
    if (!m_impl->context)
    {
        DE_LOG_ERROR("RmlUi: CreateContext failed");
        shutdown(renderer);
        return false;
    }

    if (!Rml::LoadFontFace("fonts/Roboto-Medium.ttf", "Roboto", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal))
        DE_LOG_WARN("RmlUi: font fonts/Roboto-Medium.ttf failed to load");
    auto loadFace = [](const char* path, const char* family, int weight) {
        const auto faceWeight = static_cast<Rml::Style::FontWeight>(weight);
        if (!Rml::LoadFontFace(path, family, Rml::Style::FontStyle::Normal, faceWeight))
            DE_LOG_WARN("RmlUi: font {} failed to load", path);
    };
    loadFace("fonts/Barlow-Regular.ttf", "Barlow", 400);
    loadFace("fonts/Barlow-Medium.ttf", "Barlow", 500);
    loadFace("fonts/Barlow-SemiBold.ttf", "Barlow", 600);
    loadFace("fonts/BarlowCondensed-Medium.ttf", "Barlow Condensed", 500);
    loadFace("fonts/BarlowCondensed-SemiBold.ttf", "Barlow Condensed", 600);
    loadFace("fonts/BarlowCondensed-Bold.ttf", "Barlow Condensed", 700);
    bindMainMenuModel();
    loadCredits();

    loadSettings();
    loadPause();
    loadStealth();
    startUiWatch();
    if (!Rml::Debugger::Initialise(m_impl->context))
        DE_LOG_WARN("RmlUi debugger failed to initialise");
    else
    {
        m_impl->debugger = true;
        Rml::Debugger::SetVisible(false);
        DE_LOG_INFO("RmlUi debugger ready (grave)");
    }
    m_ready = true;
    DE_LOG_INFO("RmlUi ready");
    return true;
}

void RmlUiHost::shutdown(Dark::Renderer& renderer)
{
    if (!m_impl && !m_ready)
        return;
    renderer.waitForGpu();
    if (m_impl)
    {
        m_impl->render.setRenderer(&renderer);
        if (m_impl->initialised)
        {
            Rml::Shutdown();
            m_impl->initialised = false;
        }
        m_impl->context  = nullptr;
        m_impl->document = nullptr;
        m_impl->settings = nullptr;
        m_impl->credits  = nullptr;
        m_impl->pause    = nullptr;
        m_impl->stealth  = nullptr;
        m_impl->levels   = nullptr;
        m_impl->render.releaseGpu(renderer);
        delete m_impl;
        m_impl = nullptr;
    }
    m_ready      = false;
    m_nav        = false;
    m_mouseOver  = false;
    m_debugOpen  = false;
    m_ateCancel  = false;
    m_ateAction  = false;
}

bool RmlUiHost::frontActive() const
{
    return m_ready && m_impl && m_impl->document && m_impl->document->IsVisible();
}

void RmlUiHost::presentFront(const RmlFrontMenu& menu)
{
    if (!m_ready || !m_impl || !m_impl->context)
        return;

    m_impl->lastFront         = menu;
    m_impl->events.loading    = menu.loading;
    m_impl->events.selectedId = menu.selectedId;
    if (!menu.show)
    {
        const bool settingsUp = m_impl->settings && m_impl->settings->IsVisible();
        const bool creditsUp  = m_impl->credits && m_impl->credits->IsVisible();
        if (!settingsUp && !creditsUp)
            m_nav = false;
        hideLevelList();
        if (m_impl->document && m_impl->document->IsVisible())
        {
            setFrontOpen(false);
            m_impl->document->Hide();
        }
        m_impl->armOpen = false;
        return;
    }

    if (!m_impl->document && !m_impl->frontFailed)
    {
        fillMainMenuModel(menu);
        m_impl->listener.events = &m_impl->events;
        m_impl->frontPath       = m_impl->menuModel ? "ui/menus/main_menu.rml" : "ui/menus/front.rml";
        m_impl->document        = m_impl->context->LoadDocument(m_impl->frontPath);
        if (!m_impl->document)
        {
            m_impl->frontFailed = true;
            DE_LOG_WARN("RmlUi: front document failed to load ({})", m_impl->frontPath);
            return;
        }
        m_impl->document->AddEventListener("click", &m_impl->listener);
        m_impl->document->AddEventListener("mouseover", &m_impl->listener);
        DE_LOG_INFO("RmlUi front menu ready");
    }
    if (!m_impl->document)
        return;

    const float dpi   = menu.dpi > 0.1f ? menu.dpi : 1.0f;
    const float delta = dpi - m_impl->dpi;
    if (delta > 0.01f || delta < -0.01f)
    {
        m_impl->context->SetDensityIndependentPixelRatio(dpi);
        m_impl->dpi = dpi;
    }

    if (menu.title != m_impl->titleShown)
    {
        if (Rml::Element* title = m_impl->document->GetElementById("title"))
            title->SetInnerRML(escapeRml(menu.title.empty() ? std::string("CRISPER") : menu.title));
        m_impl->titleShown = menu.title;
    }

    if (menu.loading != m_impl->loadingOn)
    {
        Rml::ElementList bodies;
        m_impl->document->GetElementsByTagName(bodies, "body");
        if (!bodies.empty() && bodies[0])
            bodies[0]->SetClass("loading", menu.loading);
        if (Rml::Element* status = m_impl->document->GetElementById("status"))
            status->SetClass("on", menu.loading);
        m_impl->loadingOn = menu.loading;
    }
    if (menu.loadingLabel != m_impl->loadingShown)
    {
        if (Rml::Element* name = m_impl->document->GetElementById("status-name"))
            name->SetInnerRML(escapeRml(menu.loadingLabel));
        m_impl->loadingShown = menu.loadingLabel;
    }

    const std::string key = rowFingerprint(menu);
    const bool        rebuilt = key != m_impl->rowKey;
    if (rebuilt)
    {
        rebuildFront(menu);
        m_impl->rowKey = key;
    }

    const bool wasVisible = m_impl->document->IsVisible();
    if (!wasVisible)
    {
        setFrontOpen(false);
        m_impl->document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->context->Update();
        m_impl->armOpen        = true;
        m_impl->suppressCancel = true;
    }
    else if (rebuilt && !m_impl->armOpen)
        focusFrontSelection();
    m_nav = true;
}

RmlFrontEvent RmlUiHost::pollFront()
{
    RmlFrontEvent event;
    if (!m_impl)
        return event;
    event.activate   = m_impl->events.activate;
    event.cancel     = m_impl->events.cancel;
    event.focusId    = m_impl->events.focusId;
    event.activateId = m_impl->events.activateId;
    m_impl->events.activate = false;
    m_impl->events.cancel   = false;
    m_impl->events.activateId.clear();
    return event;
}

void RmlUiHost::presentSettings(const RmlSettingsMenu& menu)
{
    if (!m_ready || !m_impl || !m_impl->context)
        return;

    m_impl->lastSettings = menu;
    loadSettings();
    m_impl->settingsEvents.loading = menu.loading;
    if (!menu.show)
    {
        if (m_impl->settings && m_impl->settings->IsVisible())
        {
            setSettingsOpen(false);
            m_impl->settings->Hide();
        }
        m_impl->armSettings = false;
        const bool frontUp   = m_impl->document && m_impl->document->IsVisible();
        const bool creditsUp = m_impl->credits && m_impl->credits->IsVisible();
        if (!frontUp && !creditsUp)
            m_nav = false;
        return;
    }
    if (!m_impl->settings)
        return;

    const float dpi   = menu.dpi > 0.1f ? menu.dpi : 1.0f;
    const float delta = dpi - m_impl->dpi;
    if (delta > 0.01f || delta < -0.01f)
    {
        m_impl->context->SetDensityIndependentPixelRatio(dpi);
        m_impl->dpi = dpi;
    }

    if (menu.title != m_impl->settingsTitle)
    {
        if (Rml::Element* title = m_impl->settings->GetElementById("title"))
            title->SetInnerRML(escapeRml(menu.title.empty() ? std::string("CRISPER") : menu.title));
        m_impl->settingsTitle = menu.title;
    }

    setDocumentClass(m_impl->settings, "loading", menu.loading);
    setDocumentClass(m_impl->settings, "no-controls", !menu.controlsLoaded);

    const std::string key = settingsFingerprint(menu);
    if (key != m_impl->settingsKey)
    {
        rebuildSettings(menu);
        m_impl->settingsKey = key;
    }

    if (Rml::Element* slider = m_impl->settings->GetElementById("volume"))
    {
        float want = menu.masterVolume * 100.0f;
        if (want < 0.0f)
            want = 0.0f;
        if (want > 100.0f)
            want = 100.0f;
        const float have = readVolumePercent(slider);
        const float diff = want - have;
        if ((diff < 0.0f ? -diff : diff) > 0.75f)
        {
            m_impl->applyingVolume = true;
            slider->SetAttribute("value", want);
            m_impl->applyingVolume = false;
        }
        writeVolumeReadout(m_impl->settings, readVolumePercent(slider), &m_impl->volumeShown);
    }

    if (!m_impl->settings->IsVisible())
    {
        setSettingsOpen(false);
        m_impl->settings->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->context->Update();
        m_impl->armSettings    = true;
        m_impl->suppressCancel = true;
    }
    m_nav = true;
}

bool RmlUiHost::settingsActive() const
{
    return m_ready && m_impl && m_impl->settings && m_impl->settings->IsVisible();
}

void RmlUiHost::presentCredits(bool show, float dpi)
{
    if (!m_ready || !m_impl || !m_impl->context)
        return;
    if (!show)
    {
        if (m_impl->credits && m_impl->credits->IsVisible())
            m_impl->credits->Hide();
        const bool frontUp    = m_impl->document && m_impl->document->IsVisible();
        const bool settingsUp = m_impl->settings && m_impl->settings->IsVisible();
        if (!frontUp && !settingsUp)
            m_nav = false;
        return;
    }

    loadCredits();
    if (!m_impl->credits)
        return;

    const float scale = dpi > 0.1f ? dpi : 1.0f;
    const float delta = scale - m_impl->dpi;
    if (delta > 0.01f || delta < -0.01f)
    {
        m_impl->context->SetDensityIndependentPixelRatio(scale);
        m_impl->dpi = scale;
    }
    if (!m_impl->credits->IsVisible())
    {
        resetCreditsScroll();
        m_impl->creditsCutterPlaced = false;
        m_impl->credits->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->context->Update();
        m_impl->suppressCancel = true;
    }
    m_nav = true;
}

bool RmlUiHost::creditsActive() const
{
    return m_ready && m_impl && m_impl->credits && m_impl->credits->IsVisible();
}

RmlCreditsEvent RmlUiHost::pollCredits()
{
    RmlCreditsEvent event;
    if (!m_impl)
        return event;
    event.cancel = m_impl->creditsCancel;
    m_impl->creditsCancel = false;
    return event;
}

RmlSettingsEvent RmlUiHost::pollSettings()
{
    RmlSettingsEvent event;
    if (!m_impl)
        return event;
    event.back          = m_impl->settingsEvents.back;
    event.cancel        = m_impl->settingsEvents.cancel;
    event.volumeChanged = m_impl->settingsEvents.volumeChanged;
    event.masterVolume  = m_impl->settingsEvents.masterVolume;
    m_impl->settingsEvents.back          = false;
    m_impl->settingsEvents.cancel        = false;
    m_impl->settingsEvents.volumeChanged = false;
    return event;
}

void RmlUiHost::presentPause(const RmlPauseMenu& menu)
{
    if (!m_ready || !m_impl || !m_impl->context)
        return;

    loadPause();
    if (!menu.show)
    {
        if (m_impl->pause && m_impl->pause->IsVisible())
        {
            setPauseOpen(false);
            // Hide leaves the modal flag set. A hidden modal document still blocks focus on the front page.
            m_impl->pause->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
            m_impl->pause->Hide();
        }
        m_impl->armPause = false;
        return;
    }
    if (!m_impl->pause)
        return;

    const float dpi   = menu.dpi > 0.1f ? menu.dpi : 1.0f;
    const float delta = dpi - m_impl->dpi;
    if (delta > 0.01f || delta < -0.01f)
    {
        m_impl->context->SetDensityIndependentPixelRatio(dpi);
        m_impl->dpi = dpi;
    }

    if (!m_impl->pause->IsVisible())
    {
        setPauseOpen(false);
        m_impl->pause->Show(Rml::ModalFlag::Modal, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->context->Update();
        m_impl->armPause = true;
    }
}

bool RmlUiHost::pauseActive() const
{
    return m_ready && m_impl && m_impl->pause && m_impl->pause->IsVisible();
}

RmlPauseEvent RmlUiHost::pollPause()
{
    RmlPauseEvent event;
    if (!m_impl)
        return event;
    event.resume = m_impl->pauseEvents.resume;
    event.step   = m_impl->pauseEvents.step;
    m_impl->pauseEvents.resume = false;
    m_impl->pauseEvents.step   = false;
    return event;
}

void RmlUiHost::presentStealth(const RmlStealthHud& hud)
{
    if (!m_ready || !m_impl || !m_impl->context)
        return;

    loadStealth();
    if (!hud.show)
    {
        if (m_impl->stealth && m_impl->stealth->IsVisible())
        {
            setStealthOpen(false);
            m_impl->stealth->Hide();
        }
        m_impl->armStealth = false;
        return;
    }
    if (!m_impl->stealth)
        return;

    const float dpi   = hud.dpi > 0.1f ? hud.dpi : 1.0f;
    const float delta = dpi - m_impl->dpi;
    if (delta > 0.01f || delta < -0.01f)
    {
        m_impl->context->SetDensityIndependentPixelRatio(dpi);
        m_impl->dpi = dpi;
    }

    float suspicion = hud.suspicion;
    if (suspicion < 0.0f)
        suspicion = 0.0f;
    if (suspicion > 1.0f)
        suspicion = 1.0f;
    m_impl->hud.suspicion    = suspicion;
    m_impl->hud.nearbyAlerts = hud.nearbyAlerts < 0 ? 0 : hud.nearbyAlerts;
    m_impl->hud.hidden       = hud.hidden;
    m_impl->hud.prompt       = hud.prompt;
    dirtyStealth();

    if (!m_impl->stealth->IsVisible())
    {
        setStealthOpen(false);
        m_impl->stealth->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->context->Update();
        m_impl->armStealth = true;
        return;
    }
    m_impl->context->Update();
}

bool RmlUiHost::stealthActive() const
{
    return m_ready && m_impl && m_impl->stealth && m_impl->stealth->IsVisible();
}

void RmlUiHost::pollUiFiles(bool emit, std::vector<std::string>& rml, std::vector<std::string>& rcss)
{
    if (!m_impl || m_impl->watchRoot.empty())
        return;
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::recursive_directory_iterator it(m_impl->watchRoot / "ui", fs::directory_options::skip_permission_denied, ec);
        if (ec)
            return;
        for (UiWatchFile& file : m_impl->watchFiles)
            file.seen = false;

        const auto now = std::chrono::steady_clock::now();
        const fs::recursive_directory_iterator end;
        for (; it != end; it.increment(ec))
        {
            if (ec)
                break;
            std::error_code fec;
            if (!it->is_regular_file(fec) || fec)
                continue;
            const fs::path path = it->path();
            const std::string ext = path.extension().string();
            const bool isRml = endsWithIgnoreCase(ext, ".rml");
            const bool isRcss = endsWithIgnoreCase(ext, ".rcss");
            if (!isRml && !isRcss)
                continue;
            fec.clear();
            const auto stamp = fs::last_write_time(path, fec);
            if (fec)
                continue;
            const auto bytes = fs::file_size(path, fec);
            if (fec)
                continue;
            const std::string virtualPath = virtualUiPath(m_impl->watchRoot, path);
            if (virtualPath.empty())
                continue;

            UiWatchFile* slot = nullptr;
            for (UiWatchFile& file : m_impl->watchFiles)
            {
                if (equalsIgnoreCase(file.virtualPath, virtualPath))
                {
                    slot = &file;
                    break;
                }
            }
            if (!slot)
            {
                UiWatchFile created;
                created.virtualPath = virtualPath;
                created.seen = true;
                if (!emit)
                {
                    created.stamp = stamp;
                    created.bytes = bytes;
                }
                else
                {
                    created.pending = true;
                    created.pendingStamp = stamp;
                    created.pendingBytes = bytes;
                    created.pendingAt = now;
                }
                m_impl->watchFiles.push_back(std::move(created));
                continue;
            }
            slot->seen = true;
            if (!emit)
            {
                slot->stamp = stamp;
                slot->bytes = bytes;
                slot->pending = false;
                continue;
            }
            if (slot->stamp == stamp && slot->bytes == bytes)
            {
                slot->pending = false;
                continue;
            }
            if (!slot->pending || slot->pendingStamp != stamp || slot->pendingBytes != bytes)
            {
                slot->pending = true;
                slot->pendingStamp = stamp;
                slot->pendingBytes = bytes;
                slot->pendingAt = now;
                continue;
            }
            const double age = std::chrono::duration<double>(now - slot->pendingAt).count();
            if (age < kUiWatchSettleSeconds)
                continue;
            slot->stamp = stamp;
            slot->bytes = bytes;
            slot->pending = false;
            if (isRcss)
                rcss.push_back(slot->virtualPath);
            else
                rml.push_back(slot->virtualPath);
        }

        std::vector<UiWatchFile> kept;
        kept.reserve(m_impl->watchFiles.size());
        for (UiWatchFile& file : m_impl->watchFiles)
        {
            if (file.seen)
                kept.push_back(std::move(file));
        }
    m_impl->watchFiles.swap(kept);
}

void RmlUiHost::startUiWatch()
{
    if (!m_impl || m_impl->watchStarted)
        return;
    m_impl->watchStarted = true;

    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path root = Dark::authoringContentRoot();
    fs::path ui = root.empty() ? fs::path() : root / "ui";
    if (root.empty() || !fs::is_directory(ui, ec) || ec)
    {
        root.clear();
        for (const fs::path& candidate : Dark::contentRootCandidates())
        {
            ec.clear();
            const fs::path next = candidate / "ui";
            if (fs::is_directory(next, ec) && !ec)
            {
                root = candidate;
                break;
            }
        }
    }
    if (root.empty())
    {
        DE_LOG_WARN("RmlUi watch: content/ui not found");
        return;
    }
    m_impl->watchRoot = root;
    DE_LOG_INFO("RmlUi watch: {}", (root / "ui").string());
    std::vector<std::string> ignoredRml;
    std::vector<std::string> ignoredRcss;
    pollUiFiles(false, ignoredRml, ignoredRcss);
}

void RmlUiHost::applyUiWatch()
{
    if (!m_impl || !m_impl->context)
        return;
    if (!m_impl->watchStarted)
        startUiWatch();
    if (m_impl->watchRoot.empty())
        return;

    std::vector<std::string> rml;
    std::vector<std::string> rcss;
    pollUiFiles(true, rml, rcss);

    bool skipFront = false;
    bool skipSettings = false;
    bool skipPause = false;
    bool skipStealth = false;
    bool skipCredits = false;
    for (const std::string& path : rml)
    {
        if (equalsIgnoreCase(path, "ui/menus/main_menu.rml") || (!m_impl->frontPath.empty() && equalsIgnoreCase(path, m_impl->frontPath)))
            skipFront = reloadFrontDocument();
        else if (equalsIgnoreCase(path, "ui/menus/debug_levels.rml"))
        {
            const bool visible = m_impl->levels && m_impl->levels->IsVisible();
            if (m_impl->levels)
            {
                m_impl->levels->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
                m_impl->levels->Close();
                m_impl->levels = nullptr;
            }
            m_impl->levelsFailed = false;
            m_impl->rowKey.clear();
            if (m_impl->document)
                rebuildFront(m_impl->lastFront);
            if (visible && m_impl->levels)
            {
                m_impl->levels->Show(Rml::ModalFlag::Modal, Rml::FocusFlag::None, Rml::ScrollFlag::None);
                m_impl->armLevels = true;
            }
            DE_LOG_INFO("RmlUi reload document: ui/menus/debug_levels.rml");
        }
        else if (equalsIgnoreCase(path, "ui/menus/settings.rml"))
            skipSettings = reloadSettingsDocument();
        else if (equalsIgnoreCase(path, "ui/menus/credits.rml"))
            skipCredits = reloadCreditsDocument();
        else if (equalsIgnoreCase(path, "ui/menus/pause.rml"))
            skipPause = reloadPauseDocument();
        else if (equalsIgnoreCase(path, "ui/hud/stealth.rml"))
            skipStealth = reloadStealthDocument();
    }
    if (rcss.empty())
        return;
    reloadUiStyles(skipFront, skipSettings, skipPause, skipStealth, skipCredits);
    for (const std::string& path : rcss)
        DE_LOG_INFO("RmlUi reload style: {}", path);
}

bool RmlUiHost::reloadFrontDocument()
{
    if (!m_impl || !m_impl->context)
        return false;
    if (!m_impl->document && !m_impl->frontFailed)
        return false;

    const bool visible = m_impl->document && m_impl->document->IsVisible();
    const bool wasOpen = visible && !m_impl->armOpen;
    const std::string focus = focusKeyIn(m_impl->context, m_impl->document);
    const std::string path  = m_impl->frontPath.empty() ? std::string("ui/menus/main_menu.rml") : m_impl->frontPath;
    Rml::ElementDocument* fresh = m_impl->context->LoadDocument(path);
    if (!fresh)
    {
        DE_LOG_WARN("RmlUi reload document failed: {}", path);
        return false;
    }
    if (m_impl->document)
    {
        m_impl->document->Close();
        m_impl->document = nullptr;
    }
    m_impl->frontFailed = false;
    m_impl->armOpen = false;
    m_impl->rowKey.clear();
    m_impl->titleShown.clear();
    m_impl->loadingShown.clear();
    m_impl->loadingOn = false;
    m_impl->listener.events = &m_impl->events;
    m_impl->document = fresh;
    fresh->AddEventListener("click", &m_impl->listener);
    fresh->AddEventListener("mouseover", &m_impl->listener);
    DE_LOG_INFO("RmlUi reload document: {}", path);
    if (!visible)
        return true;

    if (Rml::Element* title = fresh->GetElementById("title"))
        title->SetInnerRML(escapeRml(m_impl->lastFront.title.empty() ? std::string("CRISPER") : m_impl->lastFront.title));
    m_impl->titleShown = m_impl->lastFront.title;
    setDocumentClass(fresh, "loading", m_impl->lastFront.loading);
    if (Rml::Element* status = fresh->GetElementById("status"))
        status->SetClass("on", m_impl->lastFront.loading);
    m_impl->loadingOn = m_impl->lastFront.loading;
    if (Rml::Element* name = fresh->GetElementById("status-name"))
        name->SetInnerRML(escapeRml(m_impl->lastFront.loadingLabel));
    m_impl->loadingShown = m_impl->lastFront.loadingLabel;
    rebuildFront(m_impl->lastFront);
    m_impl->rowKey = rowFingerprint(m_impl->lastFront);
    if (wasOpen)
        setFrontOpen(true);
    else
        m_impl->armOpen = true;
    fresh->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
    if (wasOpen)
    {
        if (!focus.empty())
            focusKeyOn(fresh, focus);
        else
            focusFrontSelection();
    }
    return true;
}

bool RmlUiHost::reloadSettingsDocument()
{
    if (!m_impl || !m_impl->context)
        return false;
    if (!m_impl->settings && !m_impl->settingsFailed)
        return false;

    const bool visible = m_impl->settings && m_impl->settings->IsVisible();
    const bool wasOpen = visible && !m_impl->armSettings;
    const std::string focus = focusKeyIn(m_impl->context, m_impl->settings);
    Rml::ElementDocument* fresh = m_impl->context->LoadDocument("ui/menus/settings.rml");
    if (!fresh)
    {
        DE_LOG_WARN("RmlUi reload document failed: ui/menus/settings.rml");
        return false;
    }
    if (m_impl->settings)
    {
        m_impl->settingsListener.document = nullptr;
        m_impl->settings->Close();
        m_impl->settings = nullptr;
    }
    m_impl->settingsFailed = false;
    m_impl->armSettings = false;
    m_impl->settingsKey.clear();
    m_impl->settingsTitle.clear();
    m_impl->volumeShown = -1;
    m_impl->settingsListener.events = &m_impl->settingsEvents;
    m_impl->settingsListener.applying = &m_impl->applyingVolume;
    m_impl->settingsListener.shown = &m_impl->volumeShown;
    m_impl->settingsListener.document = fresh;
    m_impl->settings = fresh;
    fresh->AddEventListener("click", &m_impl->settingsListener);
    fresh->AddEventListener("change", &m_impl->settingsListener);
    DE_LOG_INFO("RmlUi reload document: ui/menus/settings.rml");
    if (!visible)
        return true;

    if (Rml::Element* title = fresh->GetElementById("title"))
        title->SetInnerRML(escapeRml(m_impl->lastSettings.title.empty() ? std::string("CRISPER") : m_impl->lastSettings.title));
    m_impl->settingsTitle = m_impl->lastSettings.title;
    setDocumentClass(fresh, "loading", m_impl->lastSettings.loading);
    setDocumentClass(fresh, "no-controls", !m_impl->lastSettings.controlsLoaded);
    rebuildSettings(m_impl->lastSettings);
    m_impl->settingsKey = settingsFingerprint(m_impl->lastSettings);
    if (Rml::Element* slider = fresh->GetElementById("volume"))
    {
        float want = m_impl->lastSettings.masterVolume * 100.0f;
        if (want < 0.0f)
            want = 0.0f;
        if (want > 100.0f)
            want = 100.0f;
        m_impl->applyingVolume = true;
        slider->SetAttribute("value", want);
        m_impl->applyingVolume = false;
        writeVolumeReadout(fresh, readVolumePercent(slider), &m_impl->volumeShown);
    }
    if (wasOpen)
        setSettingsOpen(true);
    else
        m_impl->armSettings = true;
    fresh->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
    if (wasOpen)
    {
        if (!focus.empty())
            focusKeyOn(fresh, focus);
        else if (Rml::Element* volume = fresh->GetElementById("volume"))
            volume->Focus(true);
    }
    return true;
}

bool RmlUiHost::reloadCreditsDocument()
{
    if (!m_impl || !m_impl->context)
        return false;
    if (!m_impl->credits && !m_impl->creditsFailed)
        return false;

    const bool visible = m_impl->credits && m_impl->credits->IsVisible();
    if (m_impl->credits)
    {
        m_impl->credits->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->credits->Close();
        m_impl->credits = nullptr;
    }
    m_impl->creditsFailed       = false;
    m_impl->creditsCutterPlaced = false;
    loadCredits();
    if (!m_impl->credits)
    {
        DE_LOG_WARN("RmlUi reload document failed: ui/menus/credits.rml");
        return true;
    }
    DE_LOG_INFO("RmlUi reload document: ui/menus/credits.rml");
    if (visible)
    {
        m_impl->credits->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
        m_impl->suppressCancel = true;
    }
    return true;
}

bool RmlUiHost::reloadPauseDocument()
{
    if (!m_impl || !m_impl->context)
        return false;
    if (!m_impl->pause && !m_impl->pauseFailed)
        return false;

    const bool visible = m_impl->pause && m_impl->pause->IsVisible();
    const bool wasOpen = visible && !m_impl->armPause;
    const std::string focus = focusKeyIn(m_impl->context, m_impl->pause);
    Rml::ElementDocument* fresh = m_impl->context->LoadDocument("ui/menus/pause.rml");
    if (!fresh)
    {
        DE_LOG_WARN("RmlUi reload document failed: ui/menus/pause.rml");
        return false;
    }
    if (m_impl->pause)
    {
        if (m_impl->pause->IsVisible())
        {
            m_impl->pause->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
            m_impl->pause->Hide();
        }
        m_impl->pause->Close();
        m_impl->pause = nullptr;
    }
    m_impl->pauseFailed = false;
    m_impl->armPause = false;
    m_impl->pauseListener.events = &m_impl->pauseEvents;
    m_impl->pause = fresh;
    fresh->AddEventListener("click", &m_impl->pauseListener);
    fresh->AddEventListener("mouseover", &m_impl->pauseListener);
    DE_LOG_INFO("RmlUi reload document: ui/menus/pause.rml");
    if (!visible)
        return true;
    if (wasOpen)
        setPauseOpen(true);
    else
        m_impl->armPause = true;
    fresh->Show(Rml::ModalFlag::Modal, Rml::FocusFlag::None, Rml::ScrollFlag::None);
    if (wasOpen)
    {
        if (!focus.empty())
            focusKeyOn(fresh, focus);
        else if (Rml::Element* resume = fresh->GetElementById("resume"))
            resume->Focus(true);
    }
    return true;
}

bool RmlUiHost::reloadStealthDocument()
{
    if (!m_impl || !m_impl->context)
        return false;
    if (!m_impl->stealth && !m_impl->stealthFailed)
        return false;

    const bool visible = m_impl->stealth && m_impl->stealth->IsVisible();
    const bool wasOpen = visible && !m_impl->armStealth;
    if (!m_impl->hudModel)
    {
        if (m_impl->stealth)
        {
            m_impl->stealth->Close();
            m_impl->stealth = nullptr;
        }
        m_impl->stealthFailed = false;
        m_impl->armStealth = false;
        loadStealth();
        if (!m_impl->stealth)
        {
            DE_LOG_WARN("RmlUi reload document failed: ui/hud/stealth.rml");
            return false;
        }
        DE_LOG_INFO("RmlUi reload document: ui/hud/stealth.rml");
        return true;
    }

    Rml::ElementDocument* fresh = m_impl->context->LoadDocument("ui/hud/stealth.rml");
    if (!fresh)
    {
        DE_LOG_WARN("RmlUi reload document failed: ui/hud/stealth.rml");
        return false;
    }
    if (m_impl->stealth)
    {
        m_impl->stealth->Close();
        m_impl->stealth = nullptr;
    }
    m_impl->stealthFailed = false;
    m_impl->armStealth = false;
    m_impl->stealth = fresh;
    dirtyStealth();
    DE_LOG_INFO("RmlUi reload document: ui/hud/stealth.rml");
    if (!visible)
        return true;
    if (wasOpen)
        setStealthOpen(true);
    else
        m_impl->armStealth = true;
    fresh->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
    return true;
}

void RmlUiHost::reloadUiStyles(bool skipFront, bool skipSettings, bool skipPause, bool skipStealth, bool skipCredits)
{
    if (!m_impl)
        return;
    if (!skipFront && m_impl->document)
        m_impl->document->ReloadStyleSheet();
    if (!skipSettings && m_impl->settings)
        m_impl->settings->ReloadStyleSheet();
    if (!skipPause && m_impl->pause)
        m_impl->pause->ReloadStyleSheet();
    if (!skipStealth && m_impl->stealth)
        m_impl->stealth->ReloadStyleSheet();
    if (!skipCredits && m_impl->credits)
        m_impl->credits->ReloadStyleSheet();
    if (m_impl->levels)
        m_impl->levels->ReloadStyleSheet();
}

bool RmlUiHost::debuggerOpen() const
{
    if (!m_impl || !m_impl->debugger || !m_impl->context)
        return false;
    if (Rml::Debugger::IsVisible())
        return true;
    const int count = m_impl->context->GetNumDocuments();
    for (int i = 0; i < count; ++i)
    {
        Rml::ElementDocument* document = m_impl->context->GetDocument(i);
        if (!document || !document->IsVisible())
            continue;
        const std::string id(document->GetId());
        if (id.rfind("rmlui-debug-", 0) == 0 && id != "rmlui-debug-hook")
            return true;
    }
    return false;
}

void RmlUiHost::update(Dark::Renderer& renderer, Dark::Input& input, bool imguiMouse, bool imguiKeyboard, float dt)
{
    m_ateCancel = false;
    m_ateAction = false;
    if (!m_ready || !m_impl || !m_impl->context)
        return;

    applyUiWatch();
    if (m_impl->debugger && !imguiKeyboard && input.keyPressed(Dark::Key::Grave))
    {
        const bool show = !Rml::Debugger::IsVisible();
        Rml::Debugger::SetVisible(show);
        DE_LOG_INFO("RmlUi debugger {}", show ? "on" : "off");
    }
    m_debugOpen = debuggerOpen();
    m_impl->render.setRenderer(&renderer);
    const int w = renderer.width() > 0 ? static_cast<int>(renderer.width()) : 1;
    const int h = renderer.height() > 0 ? static_cast<int>(renderer.height()) : 1;
    const Rml::Vector2i dims = m_impl->context->GetDimensions();
    if (dims.x != w || dims.y != h)
        m_impl->context->SetDimensions(Rml::Vector2i(w, h));
    const float ratio = static_cast<float>(h) / 1080.0f;
    const float ratioGap = ratio - m_impl->dpi;
    if (ratio > 0.1f && (ratioGap > 0.01f || ratioGap < -0.01f))
    {
        m_impl->context->SetDensityIndependentPixelRatio(ratio);
        m_impl->dpi = ratio;
    }

    const bool front    = m_impl->document && m_impl->document->IsVisible();
    const bool settings = m_impl->settings && m_impl->settings->IsVisible();
    const bool credits  = m_impl->credits && m_impl->credits->IsVisible();
    const bool pause    = m_impl->pause && m_impl->pause->IsVisible();
    const bool stealth  = m_impl->stealth && m_impl->stealth->IsVisible();
    const bool loading  = settings ? m_impl->settingsEvents.loading : m_impl->events.loading;
    const int  mods     = keyModifiers(input);
    m_impl->events.hoverId.clear();
    m_impl->pauseEvents.hoverId.clear();
    m_nav = front || settings || credits;

    if (imguiMouse)
    {
        if (m_mouseOver)
            m_impl->context->ProcessMouseLeave();
        m_mouseOver = false;
    }
    else
    {
        const bool outside = m_impl->context->ProcessMouseMove(input.mouseX(), input.mouseY(), mods);
        const bool menu    = front || settings || credits;
        m_mouseOver        = menu && !outside;
        if ((menu && !loading) || pause || m_debugOpen)
        {
            const Dark::MouseButton buttons[] = { Dark::MouseButton::Left, Dark::MouseButton::Right, Dark::MouseButton::Middle };
            for (int i = 0; i < 3; ++i)
            {
                if (input.mousePressed(buttons[i]))
                    m_impl->context->ProcessMouseButtonDown(i, mods);
                if (input.mouseReleased(buttons[i]))
                    m_impl->context->ProcessMouseButtonUp(i, mods);
            }
            const float wheel = input.mouseWheel();
            if (wheel != 0.0f && !credits)
                m_impl->context->ProcessMouseWheel(Rml::Vector2f(0.0f, -wheel), mods);
            const bool mouseMoved = input.mouseDeltaX() != 0.0 || input.mouseDeltaY() != 0.0;
            if (front && mouseMoved && !m_impl->events.hoverId.empty())
            {
                Rml::Element* hovered = findEntry(m_impl->document, m_impl->events.hoverId);
                if (!hovered && m_impl->levels)
                    hovered = findEntry(m_impl->levels, m_impl->events.hoverId);
                if (hovered && m_impl->context->GetFocusElement() != hovered)
                    hovered->Focus(true);
            }
            else if (pause && mouseMoved && !m_impl->pauseEvents.hoverId.empty())
            {
                if (Rml::Element* hovered = findEntry(m_impl->pause, m_impl->pauseEvents.hoverId))
                {
                    if (m_impl->context->GetFocusElement() != hovered)
                        hovered->Focus(true);
                }
            }
        }
    }

    const bool suppress = m_impl->suppressCancel;
    m_impl->suppressCancel = false;
    const bool cancel = (front || settings || credits) && !loading && !suppress && !imguiKeyboard
        && (input.keyPressed(Dark::Key::Escape) || input.buttonPressed(Dark::GamepadButton::B) || input.buttonPressed(Dark::GamepadButton::Back));
    if (m_impl->armOpen && front)
    {
        setFrontOpen(true);
        focusFrontSelection();
        m_impl->armOpen = false;
    }
    if (m_impl->armSettings && settings)
    {
        setSettingsOpen(true);
        if (Rml::Element* volume = m_impl->settings->GetElementById("volume"))
            volume->Focus(true);
        m_impl->armSettings = false;
    }
    if (m_impl->armPause && pause)
    {
        setPauseOpen(true);
        if (Rml::Element* resume = m_impl->pause->GetElementById("resume"))
            resume->Focus(true);
        m_impl->armPause = false;
    }
    if (m_impl->armStealth && stealth)
    {
        setStealthOpen(true);
        m_impl->armStealth = false;
    }

    if (cancel)
    {
        m_impl->direction.clear(m_impl->context, mods);
        m_impl->volumeAxis.clear();
        m_impl->scrollAxis.clear();
        if (settings)
            m_impl->settingsEvents.cancel = true;
        else if (credits)
            m_impl->creditsCancel = true;
        else
            m_impl->events.cancel = true;
        m_ateCancel = true;
    }
    else if (settings && !loading && !imguiKeyboard)
    {
        m_impl->direction.clear(m_impl->context, mods);
        updateSettingsInput(input, dt);
    }
    else if (front && !loading && !imguiKeyboard)
    {
        m_impl->volumeAxis.clear();
        m_impl->scrollAxis.clear();
        const Rml::Input::KeyIdentifier desired = menuDirection(input);
        if (desired != m_impl->direction.key)
            switchFrontColumn(static_cast<int>(desired));
        forwardMenuKeys(m_impl->context, input, mods);
        m_impl->direction.tick(m_impl->context, mods, desired, dt);
    }
    else if (credits && !loading && !imguiKeyboard)
    {
        m_impl->direction.clear(m_impl->context, mods);
        m_impl->volumeAxis.clear();
        m_impl->scrollAxis.clear();
        tickCredits(input, dt, !imguiMouse);
    }
    else if (pause && !imguiKeyboard)
    {
        m_impl->volumeAxis.clear();
        m_impl->scrollAxis.clear();
        const Rml::Input::KeyIdentifier desired = pauseDirection(input);
        m_impl->direction.tick(m_impl->context, mods, desired, dt);
        forwardPauseKeys(m_impl->context, input, mods, &m_ateAction);
    }
    else
    {
        m_impl->direction.clear(m_impl->context, mods);
        m_impl->volumeAxis.clear();
        m_impl->scrollAxis.clear();
    }

    if (front || credits)
        noteMenuDevice(input, input.mouseDeltaX() != 0.0 || input.mouseDeltaY() != 0.0);
    m_impl->context->Update();
    if (m_impl->armLevels)
    {
        focusFirstLevel();
        m_impl->armLevels = false;
    }
    if (front && m_impl->document)
    {
        m_impl->events.focusId = entryId(m_impl->context->GetFocusElement());
        rememberFrontFocus();
    }
    else
        m_impl->events.focusId.clear();
    if (credits)
        measureCredits();
}

void RmlUiHost::render(Dark::Renderer& renderer)
{
    if (!m_ready || !m_impl || !m_impl->context)
        return;
    const bool frontOn    = m_impl->document && m_impl->document->IsVisible();
    const bool settingsOn = m_impl->settings && m_impl->settings->IsVisible();
    const bool creditsOn  = m_impl->credits && m_impl->credits->IsVisible();
    const bool pauseOn    = m_impl->pause && m_impl->pause->IsVisible();
    const bool stealthOn  = m_impl->stealth && m_impl->stealth->IsVisible();
    if (!frontOn && !settingsOn && !creditsOn && !pauseOn && !stealthOn && !m_debugOpen)
        return;
    m_impl->render.setRenderer(&renderer);
    m_impl->render.begin(renderer);
    {
        const Dark::GpuScope scope(renderer.commandList(), "RmlUi", Dark::ProfileColor::Hud);
        m_impl->context->Render();
    }
    m_impl->render.end();
}
