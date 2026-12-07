#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// UTF-16 <-> UTF-8 at the Win32 edge. The engine keeps text in UTF-8; the window class, titles
// and WM_CHAR are UTF-16, and WM_UNICHAR is UTF-32. Invalid input becomes U+FFFD; nothing here
// fails or allocates beyond the returned string.

namespace Dark
{
    constexpr char32_t kReplacementChar = 0xFFFD;
    // WM_UNICHAR wParam when the sender asks whether UTF-32 characters are accepted. It is not a
    // character and must not be inserted; the window procedure answers TRUE.
    constexpr uint32_t kUnicodeNochar = 0xFFFF;

    // WM_CHAR delivers one UTF-16 code unit per message, so a character outside the BMP (emoji,
    // rare CJK) arrives as a high surrogate followed by a low surrogate in a second message.
    class Utf16Assembler
    {
    public:
        // Feeds one code unit and writes up to two finished code points to out. Returns how many:
        // 0 while a high surrogate waits for its pair, 2 when a waiting high surrogate is followed
        // by a unit that is not a low surrogate (U+FFFD, then that unit's character).
        int push(uint16_t unit, char32_t out[2]);
        // Drops a waiting high surrogate (focus loss), reporting nothing.
        void reset()
        {
            m_high = 0;
        }
        bool pending() const
        {
            return m_high != 0;
        }

    private:
        uint16_t m_high = 0;
    };

    // Appends cp as UTF-8. Surrogates and values above U+10FFFF become U+FFFD.
    void appendUtf8(char32_t cp, std::string& out);
    // Writes cp as UTF-16 into out. Surrogates and values above U+10FFFF become U+FFFD.
    // Returns 1 for a BMP character or 2 for a supplementary-plane surrogate pair.
    int appendUtf16(char32_t cp, char16_t out[2]);
    // WM_UNICHAR wParam: kUnicodeNochar returns 0 (the query, not a character). Any other value
    // is encoded as UTF-16, 1 or 2 units, with invalid code points replaced by U+FFFD.
    int utf16FromWmUnichar(uint32_t wParam, char16_t out[2]);
    // True for a character a text field should insert: not a C0/C1 control or DEL. Backspace,
    // Tab, Enter and Escape arrive as key events instead.
    bool isTextCharacter(char32_t cp);

    std::string    utf16ToUtf8(std::u16string_view text);
    std::u16string utf8ToUtf16(std::string_view text);

} // namespace Dark
