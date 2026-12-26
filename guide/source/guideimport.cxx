/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideimport.hxx"

#include "guideexport.hxx"

#include <osl/file.hxx>
#include <rtl/strbuf.hxx>
#include <rtl/uri.hxx>
#include <rtl/ustrbuf.hxx>
#include <unotools/tempfile.hxx>

#include <algorithm>
#include <map>
#include <vector>

namespace guide
{
namespace
{
bool ReadBytesFile(const OUString& rUrl, OString& rData)
{
    osl::File aFile(rUrl);
    if (aFile.open(osl_File_OpenFlag_Read) != osl::FileBase::E_None)
        return false;
    OStringBuffer aBuf;
    char aChunk[16384];
    sal_uInt64 nRead = 0;
    osl::FileBase::RC eRC;
    while ((eRC = aFile.read(aChunk, sizeof aChunk, nRead)) == osl::FileBase::E_None && nRead)
        aBuf.append(aChunk, static_cast<sal_Int32>(nRead));
    aFile.close();
    if (eRC != osl::FileBase::E_None)
        return false;
    rData = aBuf.makeStringAndClear();
    return true;
}

bool ReadUtf8File(const OUString& rUrl, OUString& rText)
{
    osl::File aFile(rUrl);
    if (aFile.open(osl_File_OpenFlag_Read) != osl::FileBase::E_None)
        return false;
    OStringBuffer aBuf;
    char aChunk[16384];
    sal_uInt64 nRead = 0;
    osl::FileBase::RC eRC;
    while ((eRC = aFile.read(aChunk, sizeof aChunk, nRead)) == osl::FileBase::E_None && nRead)
        aBuf.append(aChunk, static_cast<sal_Int32>(nRead));
    aFile.close();
    if (eRC != osl::FileBase::E_None)
        return false;
    rText = OStringToOUString(aBuf.makeStringAndClear(), RTL_TEXTENCODING_UTF8);
    return true;
}

OUString NormalizeLineEndings(const OUString& rText)
{
    OUString aResult = rText.replaceAll(u"\r\n"_ustr, u"\n"_ustr);
    return aResult.replaceAll(u"\r"_ustr, u"\n"_ustr);
}

std::vector<OUString> SplitLines(const OUString& rText)
{
    std::vector<OUString> aLines;
    sal_Int32 nStart = 0;
    const sal_Int32 nLen = rText.getLength();
    while (nStart <= nLen)
    {
        sal_Int32 nEnd = rText.indexOf(u'\n', nStart);
        if (nEnd < 0)
            nEnd = nLen;
        aLines.push_back(rText.copy(nStart, nEnd - nStart));
        if (nEnd == nLen)
            break;
        nStart = nEnd + 1;
    }
    return aLines;
}

OUString JoinLines(const std::vector<OUString>& rLines, size_t nStart, size_t nEnd)
{
    OUStringBuffer aOut;
    for (size_t i = nStart; i < nEnd; ++i)
    {
        if (i > nStart)
            aOut.append(u'\n');
        aOut.append(rLines[i]);
    }
    return aOut.makeStringAndClear();
}

struct HeadingInfo
{
    size_t nLine = 0;
    int nLevel = 0;
    OUString aTitle;
};

OUString CleanHeadingTitle(OUString aTitle)
{
    aTitle = aTitle.trim();
    aTitle = aTitle.replaceAll(u"**"_ustr, OUString());
    aTitle = aTitle.replaceAll(u"~~"_ustr, OUString());
    aTitle = aTitle.replaceAll(u"`"_ustr, OUString());
    aTitle = aTitle.replaceAll(u"<u>"_ustr, OUString());
    aTitle = aTitle.replaceAll(u"</u>"_ustr, OUString());
    aTitle = aTitle.replaceAll(u"<sup>"_ustr, OUString());
    aTitle = aTitle.replaceAll(u"</sup>"_ustr, OUString());
    aTitle = aTitle.replaceAll(u"<sub>"_ustr, OUString());
    aTitle = aTitle.replaceAll(u"</sub>"_ustr, OUString());
    aTitle = aTitle.trim();
    if (aTitle.getLength() > 1 && aTitle.startsWith(u"*"_ustr) && aTitle.endsWith(u"*"_ustr))
        aTitle = aTitle.copy(1, aTitle.getLength() - 2).trim();
    if (aTitle.getLength() > 1 && aTitle.startsWith(u"_"_ustr) && aTitle.endsWith(u"_"_ustr))
        aTitle = aTitle.copy(1, aTitle.getLength() - 2).trim();
    return aTitle;
}

void CollectHeadings(const std::vector<OUString>& rLines, std::vector<HeadingInfo>& rHeadings)
{
    bool bInFence = false;
    for (size_t i = 0; i < rLines.size(); ++i)
    {
        const OUString aTrim = rLines[i].trim();
        if (aTrim.startsWith(u"```") || aTrim.startsWith(u"~~~"))
        {
            bInFence = !bInFence;
            continue;
        }
        if (bInFence)
            continue;
        sal_Int32 nSpaces = 0;
        while (nSpaces < 3 && nSpaces < rLines[i].getLength() && rLines[i][nSpaces] == u' ')
            ++nSpaces;
        sal_Int32 nHashes = nSpaces;
        while (nHashes < rLines[i].getLength() && rLines[i][nHashes] == u'#')
            ++nHashes;
        const int nLevel = static_cast<int>(nHashes - nSpaces);
        if (nLevel < 1 || nLevel > 6)
            continue;
        if (nHashes < rLines[i].getLength() && rLines[i][nHashes] != u' ')
            continue;
        OUString aTitle = nHashes < rLines[i].getLength()
                              ? rLines[i].copy(nHashes + 1).trim()
                              : OUString();
        while (aTitle.endsWith(u"#"_ustr) && aTitle.getLength() > 1)
            aTitle = aTitle.copy(0, aTitle.getLength() - 1).trim();
        HeadingInfo aInfo;
        aInfo.nLine = i;
        aInfo.nLevel = nLevel;
        aInfo.aTitle = CleanHeadingTitle(aTitle);
        rHeadings.push_back(std::move(aInfo));
    }
}

bool LooksLikeOnlyHeadings(const OUString& rText)
{
    const std::vector<OUString> aLines = SplitLines(NormalizeLineEndings(rText));
    bool bAny = false;
    bool bInFence = false;
    for (const OUString& rLine : aLines)
    {
        const OUString aTrim = rLine.trim();
        if (aTrim.isEmpty())
            continue;
        if (aTrim.startsWith(u"```") || aTrim.startsWith(u"~~~"))
        {
            bInFence = !bInFence;
            bAny = true;
            continue;
        }
        if (bInFence)
            return false;
        sal_Int32 nHashes = 0;
        while (nHashes < rLine.getLength() && rLine[nHashes] == u' ')
            ++nHashes;
        const sal_Int32 nHashStart = nHashes;
        while (nHashes < rLine.getLength() && rLine[nHashes] == u'#')
            ++nHashes;
        const int nLevel = static_cast<int>(nHashes - nHashStart);
        if (nLevel < 1 || nLevel > 6)
            return false;
        if (nHashes < rLine.getLength() && rLine[nHashes] != u' ')
            return false;
        bAny = true;
    }
    return bAny;
}

bool SplitMarkdownText(const OUString& rText, const OUString& rFallbackTitle, int nSplitLevel,
                       std::vector<ImportedTopic>& rTopics, OUString& rError)
{
    rTopics.clear();
    const OUString aText = NormalizeLineEndings(rText);
    if (aText.trim().isEmpty())
    {
        rError = u"The document is empty"_ustr;
        return false;
    }
    const std::vector<OUString> aLines = SplitLines(aText);
    std::vector<HeadingInfo> aHeadings;
    CollectHeadings(aLines, aHeadings);
    int nLevel = nSplitLevel;
    if (nLevel <= 0)
    {
        if (!aHeadings.empty())
        {
            int aCounts[7] = {};
            for (const HeadingInfo& rHeading : aHeadings)
                ++aCounts[rHeading.nLevel];
            for (int l = 1; l <= 6; ++l)
            {
                if (aCounts[l] >= 2)
                {
                    nLevel = l;
                    break;
                }
            }
            if (nLevel == 0)
                nLevel = aHeadings.front().nLevel;
        }
    }
    std::vector<HeadingInfo> aSplitHeadings;
    if (nLevel > 0)
    {
        for (const HeadingInfo& rHeading : aHeadings)
        {
            if (rHeading.nLevel == nLevel)
                aSplitHeadings.push_back(rHeading);
        }
        if (aSplitHeadings.empty() && nSplitLevel > 0)
        {
            rError = u"No headings of the selected level were found"_ustr;
            return false;
        }
    }
    const OUString aFallback = rFallbackTitle.trim().isEmpty() ? u"Imported"_ustr
                                                               : rFallbackTitle.trim();
    if (aSplitHeadings.empty())
    {
        ImportedTopic aTopic;
        aTopic.aTitle = aFallback;
        const OUString aContent = aText.trim();
        aTopic.aContent = u"# "_ustr + aTopic.aTitle;
        if (!aContent.isEmpty())
            aTopic.aContent += u"\n\n"_ustr + aContent;
        rTopics.push_back(std::move(aTopic));
        return true;
    }
    const size_t nFirstLine = aSplitHeadings.front().nLine;
    if (nFirstLine > 0)
    {
        const OUString aPre = JoinLines(aLines, 0, nFirstLine).trim();
        if (!aPre.isEmpty() && !(nLevel > 1 && LooksLikeOnlyHeadings(aPre)))
        {
            ImportedTopic aTopic;
            aTopic.aTitle = aFallback;
            aTopic.aContent = u"# "_ustr + aTopic.aTitle + u"\n\n"_ustr + aPre;
            rTopics.push_back(std::move(aTopic));
        }
    }
    for (size_t i = 0; i < aSplitHeadings.size(); ++i)
    {
        const HeadingInfo& rHeading = aSplitHeadings[i];
        const size_t nStart = rHeading.nLine + 1;
        const size_t nEnd = i + 1 < aSplitHeadings.size() ? aSplitHeadings[i + 1].nLine
                                                          : aLines.size();
        const OUString aContent = JoinLines(aLines, nStart, nEnd).trim();
        ImportedTopic aTopic;
        aTopic.aTitle = rHeading.aTitle.trim().isEmpty() ? u"Untitled"_ustr : rHeading.aTitle.trim();
        aTopic.aContent = u"# "_ustr + aTopic.aTitle;
        if (!aContent.isEmpty())
            aTopic.aContent += u"\n\n"_ustr + aContent;
        rTopics.push_back(std::move(aTopic));
    }
    return true;
}

OUString DecodeHtmlEntities(const OUString& rText)
{
    if (rText.indexOf(u'&') < 0)
        return rText;
    OUStringBuffer aOut;
    const sal_Int32 nLen = rText.getLength();
    for (sal_Int32 i = 0; i < nLen; ++i)
    {
        const sal_Unicode c = rText[i];
        if (c != u'&')
        {
            aOut.append(c);
            continue;
        }
        const sal_Int32 nSemi = rText.indexOf(u';', i + 1);
        if (nSemi < 0 || nSemi - i > 12)
        {
            aOut.append(c);
            continue;
        }
        const OUString aEntity = rText.copy(i + 1, nSemi - i - 1);
        sal_Unicode cDecoded = 0;
        if (aEntity.startsWith(u"#x"_ustr) || aEntity.startsWith(u"#X"_ustr))
        {
            sal_Int32 nValue = 0;
            bool bOk = aEntity.getLength() > 2;
            for (sal_Int32 k = 2; k < aEntity.getLength() && bOk; ++k)
            {
                const sal_Unicode d = aEntity[k];
                int nDigit = -1;
                if (d >= u'0' && d <= u'9')
                    nDigit = d - u'0';
                else if (d >= u'a' && d <= u'f')
                    nDigit = d - u'a' + 10;
                else if (d >= u'A' && d <= u'F')
                    nDigit = d - u'A' + 10;
                if (nDigit < 0 || nValue > 0x10FFFF / 16)
                    bOk = false;
                else
                    nValue = nValue * 16 + nDigit;
            }
            if (bOk && nValue > 0 && nValue <= 0x10FFFF)
                cDecoded = static_cast<sal_Unicode>(nValue);
        }
        else if (aEntity.startsWith(u"#"))
        {
            sal_Int32 nValue = 0;
            bool bOk = aEntity.getLength() > 1;
            for (sal_Int32 k = 1; k < aEntity.getLength() && bOk; ++k)
            {
                const sal_Unicode d = aEntity[k];
                if (d < u'0' || d > u'9')
                    bOk = false;
                else if (nValue > (0x10FFFF - (d - u'0')) / 10)
                    bOk = false;
                else
                    nValue = nValue * 10 + (d - u'0');
            }
            if (bOk && nValue > 0 && nValue <= 0x10FFFF)
                cDecoded = static_cast<sal_Unicode>(nValue);
        }
        else
        {
            const OUString aName = aEntity.toAsciiLowerCase();
            if (aName == u"amp")
                cDecoded = u'&';
            else if (aName == u"lt")
                cDecoded = u'<';
            else if (aName == u"gt")
                cDecoded = u'>';
            else if (aName == u"quot")
                cDecoded = u'"';
            else if (aName == u"apos")
                cDecoded = u'\'';
            else if (aName == u"nbsp")
                cDecoded = u' ';
            else if (aName == u"mdash")
                cDecoded = 0x2014;
            else if (aName == u"ndash")
                cDecoded = 0x2013;
            else if (aName == u"hellip")
                cDecoded = 0x2026;
            else if (aName == u"laquo")
                cDecoded = 0x00AB;
            else if (aName == u"raquo")
                cDecoded = 0x00BB;
            else if (aName == u"copy")
                cDecoded = 0x00A9;
            else if (aName == u"reg")
                cDecoded = 0x00AE;
            else if (aName == u"lsquo")
                cDecoded = 0x2018;
            else if (aName == u"rsquo")
                cDecoded = 0x2019;
            else if (aName == u"ldquo")
                cDecoded = 0x201C;
            else if (aName == u"rdquo")
                cDecoded = 0x201D;
        }
        if (cDecoded)
        {
            aOut.append(cDecoded);
            i = nSemi;
        }
        else
            aOut.append(c);
    }
    return aOut.makeStringAndClear();
}

bool IsBlockTag(const OUString& rName)
{
    return rName == u"p" || rName == u"div" || rName == u"section" || rName == u"article"
           || rName == u"header" || rName == u"footer" || rName == u"main" || rName == u"nav"
           || rName == u"aside" || rName == u"figure" || rName == u"figcaption"
           || rName == u"table" || rName == u"blockquote" || rName == u"dl" || rName == u"dt"
           || rName == u"dd";
}

OUString RepeatChar(int nCount, sal_Unicode c)
{
    OUStringBuffer aOut;
    for (int i = 0; i < nCount; ++i)
        aOut.append(c);
    return aOut.makeStringAndClear();
}

class HtmlToMarkdown
{
public:
    OUString Convert(const OUString& rHtml)
    {
        sal_Int32 i = 0;
        const sal_Int32 nLen = rHtml.getLength();
        while (i < nLen)
        {
            if (rHtml[i] != u'<')
            {
                const sal_Int32 nNext = rHtml.indexOf(u'<', i);
                const sal_Int32 nEnd = nNext < 0 ? nLen : nNext;
                if (msSkipTag.isEmpty())
                    ProcessText(rHtml.copy(i, nEnd - i));
                i = nEnd;
                continue;
            }
            if (rHtml.indexOf(u"<!--"_ustr, i) == i)
            {
                const sal_Int32 nClose = rHtml.indexOf(u"-->"_ustr, i + 4);
                i = nClose < 0 ? nLen : nClose + 3;
                continue;
            }
            sal_Int32 j = i + 1;
            bool bInQuote = false;
            sal_Unicode cQuote = 0;
            while (j < nLen)
            {
                const sal_Unicode c = rHtml[j];
                if (bInQuote)
                {
                    if (c == cQuote)
                        bInQuote = false;
                }
                else if (c == u'"' || c == u'\'')
                {
                    bInQuote = true;
                    cQuote = c;
                }
                else if (c == u'>')
                    break;
                ++j;
            }
            if (j >= nLen)
                break;
            ProcessTag(rHtml.copy(i + 1, j - i - 1));
            i = j + 1;
        }
        return Cleanup(m_aOut.makeStringAndClear());
    }

private:
    static OUString Cleanup(const OUString& rText)
    {
        const std::vector<OUString> aLines = SplitLines(rText);
        std::vector<OUString> aClean;
        bool bPrevBlank = true;
        for (const OUString& rLine : aLines)
        {
            OUString aLine = rLine;
            while (aLine.endsWith(u" "_ustr) || aLine.endsWith(u"\t"_ustr))
                aLine = aLine.copy(0, aLine.getLength() - 1);
            if (aLine.trim().isEmpty())
            {
                if (bPrevBlank)
                    continue;
                bPrevBlank = true;
                aClean.push_back(OUString());
            }
            else
            {
                bPrevBlank = false;
                aClean.push_back(aLine);
            }
        }
        while (!aClean.empty() && aClean.back().trim().isEmpty())
            aClean.pop_back();
        OUStringBuffer aOut;
        for (size_t i = 0; i < aClean.size(); ++i)
        {
            if (i > 0)
                aOut.append(u'\n');
            aOut.append(aClean[i]);
        }
        return aOut.makeStringAndClear();
    }

    void StartLine()
    {
        if (!mbAtLineStart)
            return;
        mbAtLineStart = false;
        for (int i = 0; i < mnQuoteDepth; ++i)
        {
            if (i > 0)
                m_aOut.append(u' ');
            m_aOut.append(u'>');
        }
        if (mnQuoteDepth > 0)
            m_aOut.append(u' ');
    }

    void AppendChar(sal_Unicode c)
    {
        if (mbPre)
        {
            if (c == u'\n')
            {
                m_aOut.append(u'\n');
                mbAtLineStart = true;
            }
            else
            {
                StartLine();
                m_aOut.append(c);
            }
            return;
        }
        if (c == u' ' || c == u'\t' || c == u'\n' || c == u'\r' || c == 0x00A0)
        {
            if (!m_aOut.isEmpty())
                mbPendingSpace = true;
            return;
        }
        if (mbPendingSpace)
        {
            mbPendingSpace = false;
            if (!mbAtLineStart && !m_aOut.isEmpty())
            {
                const sal_Unicode cLast = m_aOut[m_aOut.getLength() - 1];
                if (cLast != u' ' && cLast != u'\n')
                    m_aOut.append(u' ');
            }
        }
        StartLine();
        m_aOut.append(c);
    }

    void AppendMarkup(const OUString& rText)
    {
        if (rText.isEmpty())
            return;
        if (mbPendingSpace && !mbAtLineStart && !m_aOut.isEmpty())
        {
            const sal_Unicode cLast = m_aOut[m_aOut.getLength() - 1];
            if (cLast != u' ' && cLast != u'\n')
                m_aOut.append(u' ');
        }
        mbPendingSpace = false;
        StartLine();
        m_aOut.append(rText);
    }

    void EnsureNewlines(int nCount)
    {
        mbPendingSpace = false;
        int nHave = 0;
        for (sal_Int32 i = m_aOut.getLength() - 1; i >= 0 && m_aOut[i] == u'\n'; --i)
            ++nHave;
        while (nHave < nCount)
        {
            m_aOut.append(u'\n');
            ++nHave;
        }
        mbAtLineStart = true;
    }

    void ProcessText(const OUString& rText)
    {
        const OUString aDecoded = DecodeHtmlEntities(rText);
        for (sal_Int32 i = 0; i < aDecoded.getLength(); ++i)
            AppendChar(aDecoded[i]);
    }

    static OUString ParseTag(const OUString& rTagText, bool& bClosing,
                             std::map<OUString, OUString>& rAttrs, bool& bSelfClosing)
    {
        bClosing = false;
        bSelfClosing = false;
        rAttrs.clear();
        OUString aText = rTagText.trim();
        if (aText.startsWith(u"/"_ustr))
        {
            bClosing = true;
            aText = aText.copy(1).trim();
        }
        if (aText.endsWith(u"/"_ustr))
        {
            bSelfClosing = true;
            aText = aText.copy(0, aText.getLength() - 1).trim();
        }
        sal_Int32 nPos = 0;
        const sal_Int32 nLen = aText.getLength();
        const sal_Int32 nNameStart = nPos;
        while (nPos < nLen && aText[nPos] != u' ' && aText[nPos] != u'\t' && aText[nPos] != u'\n'
               && aText[nPos] != u'\r')
            ++nPos;
        const OUString aName = aText.copy(nNameStart, nPos - nNameStart).toAsciiLowerCase();
        while (nPos < nLen)
        {
            while (nPos < nLen
                   && (aText[nPos] == u' ' || aText[nPos] == u'\t' || aText[nPos] == u'\n'
                       || aText[nPos] == u'\r'))
                ++nPos;
            if (nPos >= nLen)
                break;
            const sal_Int32 nAttrStart = nPos;
            while (nPos < nLen && aText[nPos] != u'=' && aText[nPos] != u' '
                   && aText[nPos] != u'\t' && aText[nPos] != u'\n' && aText[nPos] != u'\r')
                ++nPos;
            const OUString aAttrName
                = aText.copy(nAttrStart, nPos - nAttrStart).toAsciiLowerCase();
            while (nPos < nLen
                   && (aText[nPos] == u' ' || aText[nPos] == u'\t' || aText[nPos] == u'\n'
                       || aText[nPos] == u'\r'))
                ++nPos;
            OUString aValue;
            if (nPos < nLen && aText[nPos] == u'=')
            {
                ++nPos;
                while (nPos < nLen && (aText[nPos] == u' ' || aText[nPos] == u'\t'))
                    ++nPos;
                if (nPos < nLen && (aText[nPos] == u'"' || aText[nPos] == u'\''))
                {
                    const sal_Unicode cQuote = aText[nPos++];
                    const sal_Int32 nValueStart = nPos;
                    while (nPos < nLen && aText[nPos] != cQuote)
                        ++nPos;
                    aValue = aText.copy(nValueStart, nPos - nValueStart);
                    if (nPos < nLen)
                        ++nPos;
                }
                else
                {
                    const sal_Int32 nValueStart = nPos;
                    while (nPos < nLen && aText[nPos] != u' ' && aText[nPos] != u'\t'
                           && aText[nPos] != u'\n' && aText[nPos] != u'\r')
                        ++nPos;
                    aValue = aText.copy(nValueStart, nPos - nValueStart);
                }
            }
            if (!aAttrName.isEmpty())
                rAttrs[aAttrName] = DecodeHtmlEntities(aValue);
        }
        return aName;
    }

    void ProcessTag(const OUString& rTagText)
    {
        const OUString aTrim = rTagText.trim();
        if (aTrim.isEmpty() || aTrim.startsWith(u"!") || aTrim.startsWith(u"?"))
            return;
        bool bClosing = false;
        bool bSelfClosing = false;
        std::map<OUString, OUString> aAttrs;
        const OUString aName = ParseTag(aTrim, bClosing, aAttrs, bSelfClosing);
        if (aName.isEmpty())
            return;
        if (!msSkipTag.isEmpty())
        {
            if (bClosing && aName == msSkipTag)
                msSkipTag.clear();
            return;
        }
        if (!bClosing && (aName == u"head" || aName == u"script" || aName == u"style"))
        {
            if (!bSelfClosing)
                msSkipTag = aName;
            return;
        }
        if (aName == u"blockquote")
        {
            EnsureNewlines(2);
            mnQuoteDepth += bClosing ? -1 : 1;
            if (mnQuoteDepth < 0)
                mnQuoteDepth = 0;
            return;
        }
        if (aName == u"pre")
        {
            if (!bClosing)
            {
                EnsureNewlines(2);
                AppendMarkup(u"```"_ustr);
                mbPre = true;
                EnsureNewlines(1);
            }
            else
            {
                mbPre = false;
                EnsureNewlines(1);
                AppendMarkup(u"```"_ustr);
                EnsureNewlines(2);
            }
            return;
        }
        if (aName == u"ul" || aName == u"ol")
        {
            if (!bClosing)
            {
                EnsureNewlines(2);
                m_aLists.push_back({ aName == u"ol", 1 });
            }
            else if (!m_aLists.empty())
            {
                m_aLists.pop_back();
                EnsureNewlines(2);
            }
            return;
        }
        if (aName == u"li")
        {
            if (!bClosing)
            {
                EnsureNewlines(1);
                AppendMarkup(RepeatChar(4 * (m_aLists.empty() ? 0 : m_aLists.size() - 1), u' '));
                if (!m_aLists.empty() && m_aLists.back().bOrdered)
                {
                    AppendMarkup(OUString::number(m_aLists.back().nCounter++) + u". "_ustr);
                }
                else
                    AppendMarkup(u"- "_ustr);
                ++mnListItemDepth;
            }
            else
            {
                if (mnListItemDepth > 0)
                    --mnListItemDepth;
                EnsureNewlines(1);
            }
            return;
        }
        if (aName.getLength() == 2 && aName[0] == u'h' && aName[1] >= u'1' && aName[1] <= u'6')
        {
            if (!bClosing)
            {
                EnsureNewlines(2);
                AppendMarkup(RepeatChar(aName[1] - u'0', u'#') + u" "_ustr);
                ++mnHeadingDepth;
            }
            else
            {
                if (mnHeadingDepth > 0)
                    --mnHeadingDepth;
                EnsureNewlines(2);
            }
            return;
        }
        if (aName == u"br")
        {
            if (bClosing)
                return;
            if (mbPre)
                AppendChar(u'\n');
            else
                EnsureNewlines(1);
            return;
        }
        if (aName == u"hr")
        {
            if (!bClosing)
            {
                EnsureNewlines(2);
                AppendMarkup(u"---"_ustr);
                EnsureNewlines(2);
            }
            return;
        }
        if (aName == u"img")
        {
            if (bClosing)
                return;
            const auto itSrc = aAttrs.find(u"src"_ustr);
            if (itSrc == aAttrs.end() || itSrc->second.trim().isEmpty())
                return;
            const auto itAlt = aAttrs.find(u"alt"_ustr);
            const OUString aAlt = itAlt != aAttrs.end() ? itAlt->second : OUString();
            AppendMarkup(u"!["_ustr + aAlt + u"]("_ustr + itSrc->second.trim() + u")"_ustr);
            return;
        }
        if (aName == u"a")
        {
            if (mnHeadingDepth > 0)
                return;
            if (!bClosing)
            {
                const auto itHref = aAttrs.find(u"href"_ustr);
                OUString aHref = itHref != aAttrs.end() ? itHref->second.trim() : OUString();
                m_aLinkHrefs.push_back(aHref);
                if (!aHref.isEmpty())
                    AppendMarkup(u"["_ustr);
            }
            else if (!m_aLinkHrefs.empty())
            {
                const OUString aHref = m_aLinkHrefs.back();
                m_aLinkHrefs.pop_back();
                if (!aHref.isEmpty())
                    AppendMarkup(u"]("_ustr + aHref + u")"_ustr);
            }
            return;
        }
        if (aName == u"strong" || aName == u"b")
        {
            if (mnHeadingDepth > 0)
                return;
            if (!bClosing)
            {
                if (mnBold++ == 0)
                    AppendMarkup(u"**"_ustr);
            }
            else if (mnBold > 0 && --mnBold == 0)
                AppendMarkup(u"**"_ustr);
            return;
        }
        if (aName == u"em" || aName == u"i")
        {
            if (mnHeadingDepth > 0)
                return;
            if (!bClosing)
            {
                if (mnItalic++ == 0)
                    AppendMarkup(u"*"_ustr);
            }
            else if (mnItalic > 0 && --mnItalic == 0)
                AppendMarkup(u"*"_ustr);
            return;
        }
        if (aName == u"u")
        {
            if (mnHeadingDepth > 0)
                return;
            AppendMarkup(bClosing ? u"</u>"_ustr : u"<u>"_ustr);
            return;
        }
        if (aName == u"s" || aName == u"strike" || aName == u"del")
        {
            if (mnHeadingDepth > 0)
                return;
            if (!bClosing)
            {
                if (mnStrike++ == 0)
                    AppendMarkup(u"~~"_ustr);
            }
            else if (mnStrike > 0 && --mnStrike == 0)
                AppendMarkup(u"~~"_ustr);
            return;
        }
        if (aName == u"code")
        {
            if (mnHeadingDepth > 0)
                return;
            if (!mbPre)
            {
                if (!bClosing)
                {
                    if (mnCode++ == 0)
                        AppendMarkup(u"`"_ustr);
                }
                else if (mnCode > 0 && --mnCode == 0)
                    AppendMarkup(u"`"_ustr);
            }
            return;
        }
        if (aName == u"sup")
        {
            if (mnHeadingDepth > 0)
                return;
            AppendMarkup(bClosing ? u"</sup>"_ustr : u"<sup>"_ustr);
            return;
        }
        if (aName == u"sub")
        {
            if (mnHeadingDepth > 0)
                return;
            AppendMarkup(bClosing ? u"</sub>"_ustr : u"<sub>"_ustr);
            return;
        }
        if (aName == u"tr")
        {
            EnsureNewlines(bClosing ? 2 : 1);
            return;
        }
        if (aName == u"td" || aName == u"th")
        {
            if (!bClosing)
                EnsureNewlines(1);
            else
                EnsureNewlines(1);
            return;
        }
        if (aName == u"span" && aAttrs.find(u"style"_ustr) != aAttrs.end())
        {
            if (mnHeadingDepth > 0)
                return;
            const OUString aStyle = aAttrs[u"style"_ustr].toAsciiLowerCase();
            if (aStyle.indexOf(u"bold") >= 0 || aStyle.indexOf(u"700") >= 0
                || aStyle.indexOf(u"800") >= 0 || aStyle.indexOf(u"900") >= 0)
            {
                if (!bClosing)
                {
                    if (mnBold++ == 0)
                        AppendMarkup(u"**"_ustr);
                }
                else if (mnBold > 0 && --mnBold == 0)
                    AppendMarkup(u"**"_ustr);
            }
            if (aStyle.indexOf(u"italic") >= 0 || aStyle.indexOf(u"oblique") >= 0)
            {
                if (!bClosing)
                {
                    if (mnItalic++ == 0)
                        AppendMarkup(u"*"_ustr);
                }
                else if (mnItalic > 0 && --mnItalic == 0)
                    AppendMarkup(u"*"_ustr);
            }
            return;
        }
        if (IsBlockTag(aName))
        {
            if (mnListItemDepth > 0 && (aName == u"p" || aName == u"div"))
                return;
            EnsureNewlines(bClosing ? 2 : 1);
            return;
        }
    }

    struct ListState
    {
        bool bOrdered = false;
        int nCounter = 1;
    };
    OUStringBuffer m_aOut;
    bool mbPre = false;
    bool mbAtLineStart = true;
    bool mbPendingSpace = false;
    int mnQuoteDepth = 0;
    int mnBold = 0;
    int mnItalic = 0;
    int mnHeadingDepth = 0;
    int mnListItemDepth = 0;
    int mnStrike = 0;
    int mnCode = 0;
    std::vector<ListState> m_aLists;
    std::vector<OUString> m_aLinkHrefs;
    OUString msSkipTag;
};

OUString BaseNameFromUrl(const OUString& rUrl)
{
    OUString aPath = rUrl;
    const sal_Int32 nSlash = aPath.lastIndexOf(u'/');
    if (nSlash >= 0)
        aPath = aPath.copy(nSlash + 1);
    aPath = rtl::Uri::decode(aPath, rtl_UriDecodeWithCharset, RTL_TEXTENCODING_UTF8);
    const sal_Int32 nDot = aPath.lastIndexOf(u'.');
    if (nDot > 0)
        aPath = aPath.copy(0, nDot);
    return aPath.isEmpty() ? u"Imported"_ustr : aPath;
}
void CollectReferencedAssets(const OUString& rBaseDirUrl, std::vector<ImportedTopic>& rTopics,
                             std::vector<ImportedAsset>& rAssets)
{
    for (ImportedTopic& rTopic : rTopics)
    {
        sal_Int32 nPos = 0;
        while (nPos < rTopic.aContent.getLength())
        {
            const sal_Int32 nImage = rTopic.aContent.indexOf(u"!["_ustr, nPos);
            if (nImage < 0)
                break;
            const sal_Int32 nCloseBracket = rTopic.aContent.indexOf(u"]("_ustr, nImage + 2);
            if (nCloseBracket < 0)
                break;
            const sal_Int32 nCloseParen = rTopic.aContent.indexOf(u')', nCloseBracket + 2);
            if (nCloseParen < 0)
                break;
            OUString aTarget = rTopic.aContent.copy(nCloseBracket + 2, nCloseParen - nCloseBracket - 2)
                                   .trim();
            if (aTarget.startsWith(u"<"_ustr) && aTarget.endsWith(u">"_ustr)
                && aTarget.getLength() >= 2)
                aTarget = aTarget.copy(1, aTarget.getLength() - 2);
            const bool bExternal = aTarget.isEmpty() || aTarget.indexOf(u"://"_ustr) >= 0
                                   || aTarget.startsWith(u"data:"_ustr)
                                   || aTarget.startsWith(u"/"_ustr)
                                   || aTarget.startsWith(u"#"_ustr)
                                   || aTarget.startsWith(u"assets/"_ustr);
            if (!bExternal)
            {
                bool bKnown = false;
                for (const ImportedAsset& rAsset : rAssets)
                    if (rAsset.aSource == aTarget)
                        bKnown = true;
                if (!bKnown)
                {
                    const OUString aDecoded = rtl::Uri::decode(
                        aTarget, rtl_UriDecodeWithCharset, RTL_TEXTENCODING_UTF8);
                    OString aBytes;
                    if (ReadBytesFile(rBaseDirUrl + u"/"_ustr + aDecoded, aBytes))
                    {
                        ImportedAsset aAsset;
                        aAsset.aSource = aTarget;
                        aAsset.aBytes = std::move(aBytes);
                        rAssets.push_back(std::move(aAsset));
                    }
                }
            }
            nPos = nCloseParen + 1;
        }
    }
}

OUString DirectoryOfUrl(const OUString& rUrl)
{
    const sal_Int32 nSlash = rUrl.lastIndexOf(u'/');
    return nSlash > 0 ? rUrl.copy(0, nSlash) : OUString();
}

}

bool ImportMarkdownTopics(const OUString& rText, const OUString& rFallbackTitle, int nSplitLevel,
                          std::vector<ImportedTopic>& rTopics, OUString& rError)
{
    return SplitMarkdownText(rText, rFallbackTitle, nSplitLevel, rTopics, rError);
}

bool ImportHtmlTopics(const OUString& rHtml, const OUString& rFallbackTitle, int nSplitLevel,
                      std::vector<ImportedTopic>& rTopics, OUString& rError)
{
    HtmlToMarkdown aConverter;
    const OUString aMarkdown = aConverter.Convert(rHtml);
    if (aMarkdown.isEmpty())
    {
        rError = u"The document is empty"_ustr;
        return false;
    }
    return SplitMarkdownText(aMarkdown, rFallbackTitle, nSplitLevel, rTopics, rError);
}

bool ImportTopicsFromFile(const OUString& rFileUrl, int nSplitLevel,
                          std::vector<ImportedTopic>& rTopics,
                          std::vector<ImportedAsset>& rAssets, OUString& rError)
{
    rTopics.clear();
    rAssets.clear();
    const OUString aFallback = BaseNameFromUrl(rFileUrl);
    const sal_Int32 nDot = rFileUrl.lastIndexOf(u'.');
    const OUString aExt = nDot >= 0 ? rFileUrl.copy(nDot + 1).toAsciiLowerCase() : OUString();
    if (aExt == u"docx" || aExt == u"odt")
    {
        utl::TempFileNamed aTemp(nullptr, true);
        if (!aTemp.IsValid())
        {
            rError = u"Cannot create temporary files"_ustr;
            return false;
        }
        aTemp.EnableKillingFile(true);
        const OUString aDirUrl = aTemp.GetURL();
        const OUString aHtmlUrl = aDirUrl + u"/content.html"_ustr;
        if (!ConvertWithWriter(rFileUrl, aHtmlUrl, u"HTML (StarWriter)"_ustr, rError))
            return false;
        OUString aHtml;
        if (!ReadUtf8File(aHtmlUrl, aHtml))
        {
            rError = u"Cannot read the converted document"_ustr;
            return false;
        }
        if (!ImportHtmlTopics(aHtml, aFallback, nSplitLevel, rTopics, rError))
            return false;
        CollectReferencedAssets(aDirUrl, rTopics, rAssets);
        return true;
    }
    if (aExt != u"md" && aExt != u"markdown" && aExt != u"txt" && aExt != u"html"
        && aExt != u"htm" && aExt != u"xhtml")
    {
        rError = u"Unsupported import format"_ustr;
        return false;
    }
    OUString aText;
    if (!ReadUtf8File(rFileUrl, aText))
    {
        rError = u"Cannot read the file"_ustr;
        return false;
    }
    const bool bOk = (aExt == u"html" || aExt == u"htm" || aExt == u"xhtml")
                         ? ImportHtmlTopics(aText, aFallback, nSplitLevel, rTopics, rError)
                         : ImportMarkdownTopics(aText, aFallback, nSplitLevel, rTopics, rError);
    if (bOk)
        CollectReferencedAssets(DirectoryOfUrl(rFileUrl), rTopics, rAssets);
    return bOk;
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
