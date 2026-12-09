#include "Core/Utf16.h"

namespace Dark
{
    namespace
    {
        bool isHighSurrogate(uint32_t u)
        {
            return u >= 0xD800 && u <= 0xDBFF;
        }
        bool isLowSurrogate(uint32_t u)
        {
            return u >= 0xDC00 && u <= 0xDFFF;
        }
        char32_t combine(uint32_t high, uint32_t low)
        {
            return static_cast<char32_t>(0x10000 + ((high - 0xD800) << 10) + (low - 0xDC00));
        }
    } // namespace

    int Utf16Assembler::push(uint16_t unit, char32_t out[2])
    {
        int n = 0;
        if (m_high != 0)
        {
            const uint16_t high = m_high;
            m_high              = 0;
            if (isLowSurrogate(unit))
            {
                out[0] = combine(high, unit);
                return 1;
            }
            out[n++] = kReplacementChar;
        }
        if (isHighSurrogate(unit))
        {
            m_high = unit;
            return n;
        }
        out[n++] = isLowSurrogate(unit) ? kReplacementChar : static_cast<char32_t>(unit);
        return n;
    }

    void appendUtf8(char32_t cp, std::string& out)
    {
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            cp = kReplacementChar;
        if (cp < 0x80)
        {
            out.push_back(static_cast<char>(cp));
        }
        else if (cp < 0x800)
        {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else if (cp < 0x10000)
        {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    int appendUtf16(char32_t cp, char16_t out[2])
    {
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            cp = kReplacementChar;
        if (cp >= 0x10000)
        {
            const char32_t v = cp - 0x10000;
            out[0] = static_cast<char16_t>(0xD800 + (v >> 10));
            out[1] = static_cast<char16_t>(0xDC00 + (v & 0x3FF));
            return 2;
        }
        out[0] = static_cast<char16_t>(cp);
        return 1;
    }

    int utf16FromWmUnichar(uint32_t wParam, char16_t out[2])
    {
        if (wParam == kUnicodeNochar)
            return 0;
        return appendUtf16(static_cast<char32_t>(wParam), out);
    }

    bool isTextCharacter(char32_t cp)
    {
        if (cp < 0x20 || cp == 0x7F)
            return false;
        if (cp >= 0x80 && cp <= 0x9F)
            return false;
        return cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF);
    }

    std::string utf16ToUtf8(std::u16string_view text)
    {
        std::string     out;
        Utf16Assembler  assembler;
        char32_t        cps[2];
        out.reserve(text.size());
        for (const char16_t unit : text)
        {
            const int n = assembler.push(static_cast<uint16_t>(unit), cps);
            for (int i = 0; i < n; ++i)
                appendUtf8(cps[i], out);
        }
        if (assembler.pending())
            appendUtf8(kReplacementChar, out);
        return out;
    }

    std::u16string utf8ToUtf16(std::string_view text)
    {
        std::u16string out;
        out.reserve(text.size());
        size_t i = 0;
        while (i < text.size())
        {
            const uint8_t b0  = static_cast<uint8_t>(text[i]);
            char32_t      cp  = kReplacementChar;
            size_t        len = 1;
            size_t        need = 0;
            char32_t      min  = 0;
            if (b0 < 0x80)
            {
                cp = b0;
            }
            else if (b0 >= 0xC2 && b0 <= 0xDF)
            {
                need = 1;
                cp   = b0 & 0x1F;
                min  = 0x80;
            }
            else if (b0 >= 0xE0 && b0 <= 0xEF)
            {
                need = 2;
                cp   = b0 & 0x0F;
                min  = 0x800;
            }
            else if (b0 >= 0xF0 && b0 <= 0xF4)
            {
                need = 3;
                cp   = b0 & 0x07;
                min  = 0x10000;
            }
            if (need > 0)
            {
                size_t k = 1;
                for (; k <= need && i + k < text.size(); ++k)
                {
                    const uint8_t b = static_cast<uint8_t>(text[i + k]);
                    if ((b & 0xC0) != 0x80)
                        break;
                    cp = (cp << 6) | (b & 0x3F);
                }
                if (k == need + 1 && cp >= min && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF))
                {
                    len = need + 1;
                }
                else
                {
                    // A broken sequence: one U+FFFD for the lead byte and the continuation bytes read.
                    cp  = kReplacementChar;
                    len = k;
                }
            }
            char16_t  units[2];
            const int n = appendUtf16(cp, units);
            for (int iter = 0; iter < n; ++iter)
                out.push_back(units[iter]);
            i += len;
        }
        return out;
    }

} // namespace Dark
