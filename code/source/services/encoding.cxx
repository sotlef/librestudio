/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "encoding.hxx"

#include <osl/thread.h>
#include <rtl/strbuf.hxx>
#include <rtl/string.hxx>
#include <rtl/textenc.h>
#include <sal/log.hxx>
#include <sal/types.h>

#include <comphelper/scopeguard.hxx>

#include <unicode/ucsdet.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace codeservices
{
namespace
{
#if defined(SAL_BIGENDIAN)
constexpr bool bLittleEndianHost = false;
#else
constexpr bool bLittleEndianHost = true;
#endif

/// Whether a file that does not say what it is holds text two bytes at a time,
/// and which way round.  This is the only reading in which one byte position is
/// nearly the same byte everywhere: 0x04 for every Cyrillic letter, 0x00 for
/// every character of an ASCII one, while the other position carries the letters
/// themselves.  Text in a single byte encoding gives both positions the same
/// alphabet, so its two counts come out alike -- which is what makes the test safe
/// to run before the UTF-8 one, since UTF-16LE of mostly ASCII is also a legal
/// UTF-8 file (0x00 and 0x04 are plain characters there).
///
/// The NUL is required on the quiet side on purpose: it is what the characters
/// that are ASCII too contribute, and its absence is what keeps a comma-separated
/// list of single digits out -- whose quiet side is a comma and which would
/// otherwise come back as Glagolitic.  The price is a file that is nothing but
/// Cyrillic letters, with no space or newline in it to leave a NUL behind: no
/// shape tells that from a list of digits separated by one repeated byte, so it is
/// read as UTF-8 and the Encoding menu is what puts it right.
bool LooksLikeUtf16(const std::string_view& rBytes, bool& rLittleEndian)
{
    rLittleEndian = false;
    if (rBytes.size() < 8 || rBytes.size() % 2 != 0)
        return false;
    const size_t nPairs = std::min<size_t>(rBytes.size() / 2, 512);
    bool aSeen[2][256] = {};
    for (size_t i = 0; i < nPairs; ++i)
    {
        aSeen[0][static_cast<unsigned char>(rBytes[i * 2])] = true;
        aSeen[1][static_cast<unsigned char>(rBytes[i * 2 + 1])] = true;
    }
    size_t nDistinct[2] = { 0, 0 };
    bool bSawNul[2] = { false, false };
    for (size_t nPosition = 0; nPosition < 2; ++nPosition)
    {
        for (unsigned nValue = 0; nValue < 256; ++nValue)
        {
            if (!aSeen[nPosition][nValue])
                continue;
            ++nDistinct[nPosition];
            if (nValue == 0)
                bSawNul[nPosition] = true;
        }
    }
    const bool bFirstCarriesText = nDistinct[0] > 4 && nDistinct[1] <= 3 && bSawNul[1];
    const bool bSecondCarriesText = nDistinct[1] > 4 && nDistinct[0] <= 3 && bSawNul[0];
    if (bFirstCarriesText == bSecondCarriesText)
        return false; // both or neither: the file has nothing to say
    // The quiet byte of a little endian character is its second one.
    rLittleEndian = bFirstCarriesText;
    return true;
}

/// Where a name has to be recognised from the outside as well: what ICU's
/// detector answers with is its own spelling of the same encoding.
struct IcuEncodingName
{
    const char* pIcuName;
    const char* pName;
};

constexpr IcuEncodingName aIcuNames[] = {
    { "UTF-8", "UTF-8" },
    { "UTF-16LE", "UTF-16LE" },
    { "UTF-16BE", "UTF-16BE" },
    { "windows-1250", "Windows-1250" },
    { "windows-1251", "Windows-1251" },
    { "windows-1252", "Windows-1252" },
    { "windows-1253", "Windows-1253" },
    { "windows-1254", "Windows-1254" },
    { "windows-1255", "Windows-1255" },
    { "windows-1256", "Windows-1256" },
    { "windows-874", "Windows-874" },
    { "windows-1258", "Windows-1258" },
    { "windows-932", "Windows-932" },
    { "windows-936", "Windows-936" },
    { "windows-949", "Windows-949" },
    { "windows-950", "Windows-950" },
    { "ISO-8859-1", "ISO-8859-1" },
    { "ISO-8859-2", "ISO-8859-2" },
    { "ISO-8859-4", "ISO-8859-4" },
    { "ISO-8859-5", "ISO-8859-5" },
    { "ISO-8859-7", "ISO-8859-7" },
    { "ISO-8859-13", "ISO-8859-13" },
    { "ISO-8859-15", "ISO-8859-15" },
    { "KOI8-R", "KOI8-R" },
    { "KOI8-U", "KOI8-U" },
    { "IBM-866", "CP866" },
    { "Shift_JIS", "Shift-JIS" },
    { "EUC-JP", "EUC-JP" },
    { "GB18030", "GB18030" },
    { "Big5", "Big5" },
    { "EUC-KR", "EUC-KR" },
};

/// The bytes of a file that are its text, less a byte-order mark that belongs to
/// the encoding being read.  A mark left in the text would show as a U+FEFF at
/// the start of the first line, which is what an editor is expected not to do.
std::string_view WithoutByteOrderMark(std::string_view rBytes, const TextEncodingInfo& rInfo)
{
    if (rInfo.eKind == TextEncodingKind::Byte && rInfo.eEncoding == RTL_TEXTENCODING_UTF8
        && rBytes.size() >= 3
        && static_cast<unsigned char>(rBytes[0]) == 0xEF
        && static_cast<unsigned char>(rBytes[1]) == 0xBB
        && static_cast<unsigned char>(rBytes[2]) == 0xBF)
    {
        return rBytes.substr(3);
    }
    return rBytes;
}

/// Whether the bytes could be UTF-8 for the whole of their length, which is the
/// one question a file answering "UTF-8" has to survive: a file in a single byte
/// encoding with a few high bytes in it is not UTF-8, and reading it as though it
/// were is how Cyrillic text comes out as private-use glyphs.
bool IsUtf8(std::string_view rBytes)
{
    const size_t nLength = rBytes.size();
    for (size_t i = 0; i < nLength;)
    {
        const unsigned char nLead = static_cast<unsigned char>(rBytes[i]);
        // A NUL is a character UTF-8 can spell and that no text file holds: it is
        // a two byte encoding leaking through, so the file is not UTF-8 text.
        if (nLead == 0x00)
            return false;
        if (nLead < 0x80)
        {
            ++i;
            continue;
        }
        size_t nExtra = 0;
        sal_uInt32 nValue = 0;
        sal_uInt32 nMinimum = 0; // what the sequence has to reach, so that an
                                 // overlong spelling ("C0 80" for NUL) is refused
        if ((nLead & 0xE0) == 0xC0)
        {
            nExtra = 1;
            nValue = nLead & 0x1F;
            nMinimum = 0x80;
        }
        else if ((nLead & 0xF0) == 0xE0)
        {
            nExtra = 2;
            nValue = nLead & 0x0F;
            nMinimum = 0x800;
        }
        else if ((nLead & 0xF8) == 0xF0)
        {
            nExtra = 3;
            nValue = nLead & 0x07;
            nMinimum = 0x10000;
        }
        else
            return false; // 11111xxx, or a bare continuation byte: not UTF-8
        if (i + nExtra >= nLength)
            return false; // the sequence runs off the end of the file
        for (size_t nFollow = 1; nFollow <= nExtra; ++nFollow)
        {
            const unsigned char nFollowed = static_cast<unsigned char>(rBytes[i + nFollow]);
            if ((nFollowed & 0xC0) != 0x80)
                return false;
            nValue = (nValue << 6) | (nFollowed & 0x3F);
        }
        // past the last code point, or one of the surrogate halves UTF-16 has to
        // borrow and UTF-8 has no business spelling out
        if (nValue < nMinimum || nValue > 0x10FFFF || (nValue >= 0xD800 && nValue <= 0xDFFF))
            return false;
        i += nExtra + 1;
    }
    return true;
}

void DecodeUtf16(std::string_view rBytes, bool bBigEndianFile, OUString& rText)
{
    // A mark in the file wins over the encoding that was asked for: it is the
    // file saying what it is, and the two orders are not two spellings of the
    // same characters but a different character for every one of them.
    if (rBytes.size() >= 2)
    {
        const unsigned char nFirst = static_cast<unsigned char>(rBytes[0]);
        const unsigned char nSecond = static_cast<unsigned char>(rBytes[1]);
        if (nFirst == 0xFF && nSecond == 0xFE)
        {
            bBigEndianFile = false;
            rBytes = rBytes.substr(2);
        }
        else if (nFirst == 0xFE && nSecond == 0xFF)
        {
            bBigEndianFile = true;
            rBytes = rBytes.substr(2);
        }
    }

    // A trailing odd byte is a truncated file, not a character.
    const sal_Int32 nUnits = static_cast<sal_Int32>(rBytes.size() / 2);
    std::vector<sal_Unicode> aUnits(nUnits);
    if (nUnits)
    {
        std::memcpy(aUnits.data(), rBytes.data(), static_cast<size_t>(nUnits) * sizeof(sal_Unicode));
        if (bBigEndianFile == bLittleEndianHost)
            for (sal_Unicode& rUnit : aUnits)
                rUnit = ((rUnit & 0x00FF) << 8) | ((rUnit & 0xFF00) >> 8);
    }
    rText = nUnits ? OUString(aUnits.data(), nUnits) : OUString();
}

OString EncodeUtf16(const OUString& rText, bool bBigEndianFile, bool bWriteByteOrderMark)
{
    const sal_Int32 nUnits = rText.getLength();
    std::vector<sal_Unicode> aUnits(nUnits);
    if (nUnits)
    {
        std::memcpy(aUnits.data(), rText.getStr(), static_cast<size_t>(nUnits) * sizeof(sal_Unicode));
        if (bBigEndianFile == bLittleEndianHost)
            for (sal_Unicode& rUnit : aUnits)
                rUnit = ((rUnit & 0x00FF) << 8) | ((rUnit & 0xFF00) >> 8);
    }

    OStringBuffer aBytes;
    if (bWriteByteOrderMark)
    {
        const char aMark[2] = { bBigEndianFile ? char(0xFE) : char(0xFF),
                                bBigEndianFile ? char(0xFF) : char(0xFE) };
        aBytes.append(aMark, 2);
    }
    if (nUnits)
        aBytes.append(reinterpret_cast<const char*>(aUnits.data()), nUnits * 2);
    return aBytes.makeStringAndClear();
}
}

const std::vector<TextEncodingInfo>& TextEncodings()
{
    // In the order a menu shows them: the encodings a file says for itself
    // first, then the ones a user has to know a file was written in -- with
    // Cyrillic before the rest because that is the family a file that is not
    // UTF-8 most often turns out to be on the machines this is written for.
    static const std::vector<TextEncodingInfo> aList = {
        { u"UTF-8"_ustr, u"Unicode (UTF-8)"_ustr, u"Unicode"_ustr, RTL_TEXTENCODING_UTF8,
          TextEncodingKind::Byte, false },
        { u"UTF-8-BOM"_ustr, u"Unicode (UTF-8 with byte-order mark)"_ustr, u"Unicode"_ustr,
          RTL_TEXTENCODING_UTF8, TextEncodingKind::Byte, true },
        { u"UTF-16LE"_ustr, u"Unicode (UTF-16 little endian)"_ustr, u"Unicode"_ustr,
          RTL_TEXTENCODING_UNICODE, TextEncodingKind::Utf16LittleEndian, true },
        { u"UTF-16BE"_ustr, u"Unicode (UTF-16 big endian)"_ustr, u"Unicode"_ustr,
          RTL_TEXTENCODING_UNICODE, TextEncodingKind::Utf16BigEndian, true },
        { u"ANSI"_ustr, u"ANSI (the encoding of this system)"_ustr, u"System"_ustr,
          RTL_TEXTENCODING_DONTKNOW, TextEncodingKind::System, false },

        { u"Windows-1251"_ustr, u"Cyrillic (Windows-1251)"_ustr, u"Cyrillic"_ustr,
          RTL_TEXTENCODING_MS_1251, TextEncodingKind::Byte, false },
        { u"ISO-8859-5"_ustr, u"Cyrillic (ISO-8859-5)"_ustr, u"Cyrillic"_ustr,
          RTL_TEXTENCODING_ISO_8859_5, TextEncodingKind::Byte, false },
        { u"KOI8-R"_ustr, u"Cyrillic (KOI8-R)"_ustr, u"Cyrillic"_ustr, RTL_TEXTENCODING_KOI8_R,
          TextEncodingKind::Byte, false },
        { u"KOI8-U"_ustr, u"Cyrillic (KOI8-U)"_ustr, u"Cyrillic"_ustr, RTL_TEXTENCODING_KOI8_U,
          TextEncodingKind::Byte, false },
        { u"CP866"_ustr, u"Cyrillic (CP-866)"_ustr, u"Cyrillic"_ustr, RTL_TEXTENCODING_IBM_866,
          TextEncodingKind::Byte, false },

        { u"ISO-8859-1"_ustr, u"Western European (ISO-8859-1)"_ustr, u"Western European"_ustr,
          RTL_TEXTENCODING_ISO_8859_1, TextEncodingKind::Byte, false },
        { u"ISO-8859-15"_ustr, u"Western European (ISO-8859-15)"_ustr, u"Western European"_ustr,
          RTL_TEXTENCODING_ISO_8859_15, TextEncodingKind::Byte, false },
        { u"Windows-1252"_ustr, u"Western European (Windows-1252)"_ustr, u"Western European"_ustr,
          RTL_TEXTENCODING_MS_1252, TextEncodingKind::Byte, false },
        { u"ISO-8859-2"_ustr, u"Central European (ISO-8859-2)"_ustr, u"Central European"_ustr,
          RTL_TEXTENCODING_ISO_8859_2, TextEncodingKind::Byte, false },
        { u"Windows-1250"_ustr, u"Central European (Windows-1250)"_ustr, u"Central European"_ustr,
          RTL_TEXTENCODING_MS_1250, TextEncodingKind::Byte, false },
        { u"ISO-8859-4"_ustr, u"Baltic (ISO-8859-4)"_ustr, u"Baltic"_ustr,
          RTL_TEXTENCODING_ISO_8859_4, TextEncodingKind::Byte, false },
        { u"ISO-8859-13"_ustr, u"Baltic (ISO-8859-13)"_ustr, u"Baltic"_ustr,
          RTL_TEXTENCODING_ISO_8859_13, TextEncodingKind::Byte, false },
        { u"Windows-1257"_ustr, u"Baltic (Windows-1257)"_ustr, u"Baltic"_ustr,
          RTL_TEXTENCODING_MS_1257, TextEncodingKind::Byte, false },
        { u"ISO-8859-7"_ustr, u"Greek (ISO-8859-7)"_ustr, u"Greek"_ustr,
          RTL_TEXTENCODING_ISO_8859_7, TextEncodingKind::Byte, false },
        { u"Windows-1253"_ustr, u"Greek (Windows-1253)"_ustr, u"Greek"_ustr,
          RTL_TEXTENCODING_MS_1253, TextEncodingKind::Byte, false },
        { u"Windows-1254"_ustr, u"Turkish (Windows-1254)"_ustr, u"Turkish"_ustr,
          RTL_TEXTENCODING_MS_1254, TextEncodingKind::Byte, false },
        { u"Windows-1255"_ustr, u"Hebrew (Windows-1255)"_ustr, u"Hebrew"_ustr,
          RTL_TEXTENCODING_MS_1255, TextEncodingKind::Byte, false },
        { u"Windows-1256"_ustr, u"Arabic (Windows-1256)"_ustr, u"Arabic"_ustr,
          RTL_TEXTENCODING_MS_1256, TextEncodingKind::Byte, false },
        { u"Windows-874"_ustr, u"Thai (Windows-874)"_ustr, u"Thai"_ustr, RTL_TEXTENCODING_MS_874,
          TextEncodingKind::Byte, false },
        { u"Windows-1258"_ustr, u"Vietnamese (Windows-1258)"_ustr, u"Vietnamese"_ustr,
          RTL_TEXTENCODING_MS_1258, TextEncodingKind::Byte, false },
        { u"Shift-JIS"_ustr, u"Japanese (Shift-JIS)"_ustr, u"Japanese"_ustr,
          RTL_TEXTENCODING_SHIFT_JIS, TextEncodingKind::Byte, false },
        { u"EUC-JP"_ustr, u"Japanese (EUC-JP)"_ustr, u"Japanese"_ustr, RTL_TEXTENCODING_EUC_JP,
          TextEncodingKind::Byte, false },
        { u"Windows-932"_ustr, u"Japanese (Windows-932)"_ustr, u"Japanese"_ustr,
          RTL_TEXTENCODING_MS_932, TextEncodingKind::Byte, false },
        { u"GB18030"_ustr, u"Chinese Simplified (GB18030)"_ustr, u"Chinese Simplified"_ustr,
          RTL_TEXTENCODING_GB_18030, TextEncodingKind::Byte, false },
        { u"Windows-936"_ustr, u"Chinese Simplified (Windows-936)"_ustr, u"Chinese Simplified"_ustr,
          RTL_TEXTENCODING_MS_936, TextEncodingKind::Byte, false },
        { u"Big5"_ustr, u"Chinese Traditional (Big5)"_ustr, u"Chinese Traditional"_ustr,
          RTL_TEXTENCODING_BIG5, TextEncodingKind::Byte, false },
        { u"Windows-950"_ustr, u"Chinese Traditional (Windows-950)"_ustr,
          u"Chinese Traditional"_ustr, RTL_TEXTENCODING_MS_950, TextEncodingKind::Byte, false },
        { u"EUC-KR"_ustr, u"Korean (EUC-KR)"_ustr, u"Korean"_ustr, RTL_TEXTENCODING_EUC_KR,
          TextEncodingKind::Byte, false },
        { u"Windows-949"_ustr, u"Korean (Windows-949)"_ustr, u"Korean"_ustr,
          RTL_TEXTENCODING_MS_949, TextEncodingKind::Byte, false },
    };
    return aList;
}

std::vector<OUString> TextEncodingNames()
{
    std::vector<OUString> aNames;
    aNames.reserve(TextEncodings().size());
    for (const TextEncodingInfo& rInfo : TextEncodings())
        aNames.push_back(rInfo.aName);
    return aNames;
}

const TextEncodingInfo& TextEncodingOfName(const OUString& rName)
{
    const auto pUtf8 = &TextEncodings().front(); // UTF-8 is the first of them
    if (rName.isEmpty())
        return *pUtf8;
    for (const TextEncodingInfo& rInfo : TextEncodings())
        if (rInfo.aName == rName)
            return rInfo;
    return *pUtf8;
}

bool IsTextEncodingName(const OUString& rName)
{
    return std::any_of(TextEncodings().begin(), TextEncodings().end(),
                       [&rName](const TextEncodingInfo& rInfo) { return rInfo.aName == rName; });
}

const TextEncodingInfo& DetectTextEncoding(const OString& rBytes)
{
    const OUString aUtf8Name = u"UTF-8"_ustr;
    if (rBytes.isEmpty())
        return TextEncodingOfName(aUtf8Name);

    std::string_view aAll(rBytes.getStr(), rBytes.getLength());
    const unsigned char nFirst = static_cast<unsigned char>(aAll[0]);
    const unsigned char nSecond = aAll.size() > 1 ? static_cast<unsigned char>(aAll[1]) : 0;
    const unsigned char nThird = aAll.size() > 2 ? static_cast<unsigned char>(aAll[2]) : 0;
    if (nFirst == 0xEF && nSecond == 0xBB && nThird == 0xBF)
        return TextEncodingOfName(u"UTF-8-BOM"_ustr);
    if (nFirst == 0xFF && nSecond == 0xFE)
        return TextEncodingOfName(u"UTF-16LE"_ustr);
    if (nFirst == 0xFE && nSecond == 0xFF)
        return TextEncodingOfName(u"UTF-16BE"_ustr);

    // Two-byte text before the UTF-8 test, because the two overlap the wrong way
    // round: a UTF-16LE file of mostly Latin or Cyrillic text is also a legal
    // UTF-8 file, and the UTF-8 reading of it is a page of control characters.
    bool bLittleEndian = false;
    if (LooksLikeUtf16(aAll, bLittleEndian))
        return TextEncodingOfName(bLittleEndian ? u"UTF-16LE"_ustr : u"UTF-16BE"_ustr);

    // UTF-8 says so by being UTF-8: bytes 0x80 and up only ever as part of a
    // sequence that reaches a value too big for fewer of them.
    if (IsUtf8(aAll))
        return TextEncodingOfName(aUtf8Name);

    // Beyond that a file is a pile of bytes and has to be read for what it
    // looks like.  ICU's detector is what the office already uses for this
    // (tools/source/stream/stream.cxx's does the same for SvStream).
    UErrorCode aError = U_ZERO_ERROR;
    UCharsetDetector* pDetector = ucsdet_open(&aError);
    if (!U_SUCCESS(aError))
        return TextEncodingOfName(u"ANSI"_ustr);
    const comphelper::ScopeGuard xCloseGuard(
        [pDetector]
        { ucsdet_close(pDetector); });
    // The whole of a big file is not needed to tell KOI8-R from CP1251, and ICU
    // reads only what it is given.
    const std::string_view aSample = aAll.size() > 65536 ? aAll.substr(0, 65536) : aAll;
    ucsdet_setText(pDetector, aSample.data(), static_cast<int32_t>(aSample.size()), &aError);
    if (!U_SUCCESS(aError))
        return TextEncodingOfName(u"ANSI"_ustr);

    int32_t nMatches = 0;
    const UCharsetMatch** pMatches = ucsdet_detectAll(pDetector, &nMatches, &aError);
    if (!U_SUCCESS(aError) || !nMatches)
        return TextEncodingOfName(u"ANSI"_ustr);

    // The multi byte families are guessed at from too little to be trusted, as
    // the office's own detector found (a UTF-16 file without a mark looks like
    // Shift-JIS to anything reading it two bytes at a time).
    static const char* const aSkipLowConfidence[] = { "UTF-16LE", "UTF-16BE", "Shift_JIS",
                                                      "GB18030", "Big5" };
    for (int32_t i = 0; i < nMatches; ++i)
    {
        const char* pIcuName = ucsdet_getName(pMatches[i], &aError);
        const int32_t nConfidence = ucsdet_getConfidence(pMatches[i], &aError);
        if (!pIcuName)
            continue;
        if (nConfidence <= 20
            && std::any_of(std::begin(aSkipLowConfidence), std::end(aSkipLowConfidence),
                           [pIcuName](const char* pSkip) { return std::strcmp(pSkip, pIcuName) == 0; }))
        {
            continue;
        }
        for (const IcuEncodingName& rEntry : aIcuNames)
            if (std::strcmp(rEntry.pIcuName, pIcuName) == 0)
                return TextEncodingOfName(OUString::createFromAscii(rEntry.pName));
        break; // the best answer is one of the names nothing here knows
    }

    // Nothing to go on: what the machine writes by itself, which is what an
    // editor shows when it has to show something.
    return TextEncodingOfName(u"ANSI"_ustr);
}

bool DecodeBytes(const OString& rBytes, const TextEncodingInfo& rInfo, OUString& rText)
{
    std::string_view aAll(rBytes.getStr(), rBytes.getLength());
    if (rInfo.eKind == TextEncodingKind::Utf16LittleEndian)
    {
        DecodeUtf16(aAll, false, rText);
        return true;
    }
    if (rInfo.eKind == TextEncodingKind::Utf16BigEndian)
    {
        DecodeUtf16(aAll, true, rText);
        return true;
    }

    rtl_TextEncoding eEncoding = rInfo.eEncoding;
    if (rInfo.eKind == TextEncodingKind::System)
        eEncoding = osl_getThreadTextEncoding();

    const std::string_view aPayload = WithoutByteOrderMark(aAll, rInfo);
    // Strict first: only then can the caller be told that the bytes are not this
    // encoding, which is the difference between a file that is UTF-8 and one that
    // a wrong guess made unreadable.
    OUString aStrict;
    if (rtl_convertStringToUString(&aStrict.pData, aPayload.data(),
                                   static_cast<sal_Int32>(aPayload.size()), eEncoding,
                                   RTL_TEXTTOUNICODE_FLAGS_UNDEFINED_ERROR
                                       | RTL_TEXTTOUNICODE_FLAGS_INVALID_ERROR))
    {
        rText = aStrict;
        return true;
    }
    // The bytes are not this encoding, and the user still has to see the file to
    // be able to choose another encoding for it: what cannot be read becomes a
    // private glyph rather than nothing at all.
    rText = OUString(aPayload.data(), static_cast<sal_Int32>(aPayload.size()), eEncoding,
                     RTL_TEXTTOUNICODE_FLAGS_UNDEFINED_MAPTOPRIVATE);
    return false;
}

OString EncodeText(const OUString& rText, const TextEncodingInfo& rInfo)
{
    if (rInfo.eKind == TextEncodingKind::Utf16LittleEndian)
        return EncodeUtf16(rText, false, rInfo.bWriteByteOrderMark);
    if (rInfo.eKind == TextEncodingKind::Utf16BigEndian)
        return EncodeUtf16(rText, true, rInfo.bWriteByteOrderMark);

    rtl_TextEncoding eEncoding = rInfo.eEncoding;
    if (rInfo.eKind == TextEncodingKind::System)
        eEncoding = osl_getThreadTextEncoding();

    OStringBuffer aBytes;
    if (rInfo.bWriteByteOrderMark && eEncoding == RTL_TEXTENCODING_UTF8)
        aBytes.append("\xEF\xBB\xBF", 3);
    aBytes.append(OUStringToOString(rText, eEncoding));
    return aBytes.makeStringAndClear();
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
