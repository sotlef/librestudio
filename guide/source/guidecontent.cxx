/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guidecontent.hxx"

#include <rtl/strbuf.hxx>
#include <rtl/ustrbuf.hxx>

#include <md4c.h>

#include <unicode/uchar.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace guide::content
{
bool IsSpaceChar(sal_Unicode c)
{
    return c == u' ' || c == u'\t' || c == u'\n' || c == u'\r';
}

bool IsAsciiLetter(sal_Unicode c)
{
    return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z');
}

constexpr sal_Int32 PtToTwip(sal_Int32 nPt) { return nPt * 20; }

sal_Int32 TwipToPt(sal_Int32 nTwip)
{
    if (nTwip >= 0)
        return (nTwip + 10) / 20;
    return (nTwip - 10) / 20;
}

constexpr sal_Int32 ListIndentTwip(sal_Int16 nLevel)
{
    return 720 + std::max<sal_Int32>(0, nLevel) * 360;
}

ParagraphFormat DefaultParagraphFormat(ParagraphStyle eStyle)
{
    ParagraphFormat aFormat;
    switch (eStyle)
    {
        case ParagraphStyle::Heading1:
            aFormat.nSpaceAbovePt = 12;
            aFormat.nSpaceBelowPt = 6;
            break;
        case ParagraphStyle::Heading2:
            aFormat.nSpaceAbovePt = 10;
            aFormat.nSpaceBelowPt = 4;
            break;
        case ParagraphStyle::Heading3:
            aFormat.nSpaceAbovePt = 8;
            aFormat.nSpaceBelowPt = 3;
            break;
        case ParagraphStyle::Quote:
            aFormat.nLeftIndentPt = 24;
            aFormat.nRightIndentPt = 12;
            aFormat.nSpaceAbovePt = 4;
            aFormat.nSpaceBelowPt = 4;
            break;
        case ParagraphStyle::Code:
            aFormat.nLeftIndentPt = 18;
            aFormat.nSpaceAbovePt = 2;
            aFormat.nSpaceBelowPt = 2;
            break;
        case ParagraphStyle::Normal:
            break;
    }
    return aFormat;
}

CharState DefaultCharState(const OUString& rDefaultFontFamily, ParagraphStyle eStyle)
{
    CharState aState;
    aState.sFontFamily = rDefaultFontFamily;
    switch (eStyle)
    {
        case ParagraphStyle::Heading1:
            aState.bBold = true;
            aState.nFontSizePt = 24;
            break;
        case ParagraphStyle::Heading2:
            aState.bBold = true;
            aState.nFontSizePt = 18;
            break;
        case ParagraphStyle::Heading3:
            aState.bBold = true;
            aState.nFontSizePt = 14;
            break;
        case ParagraphStyle::Quote:
            aState.bItalic = true;
            break;
        case ParagraphStyle::Code:
            aState.sFontFamily = u"Liberation Mono"_ustr;
            aState.nFontSizePt = 11;
            break;
        case ParagraphStyle::Normal:
            break;
    }
    return aState;
}

void AppendCodePoint(OUStringBuffer& rOut, sal_uInt32 nCode)
{
    if (nCode <= 0xFFFF)
    {
        rOut.append(static_cast<sal_Unicode>(nCode));
        return;
    }
    nCode -= 0x10000;
    rOut.append(static_cast<sal_Unicode>(0xD800 + (nCode >> 10)));
    rOut.append(static_cast<sal_Unicode>(0xDC00 + (nCode & 0x3FF)));
}

OUString DecodeHtmlEntities(const OUString& rText)
{
    OUStringBuffer aOut;
    const sal_Int32 nLen = rText.getLength();
    sal_Int32 i = 0;
    while (i < nLen)
    {
        if (rText[i] != u'&')
        {
            aOut.append(rText[i++]);
            continue;
        }
        const sal_Int32 nSemi = rText.indexOf(u';', i + 1);
        if (nSemi < 0 || nSemi - i > 32)
        {
            aOut.append(rText[i++]);
            continue;
        }
        const OUString aName = rText.copy(i + 1, nSemi - i - 1);
        bool bHandled = true;
        sal_uInt32 nCode = 0;
        if (aName == u"amp"_ustr)
            aOut.append(u'&');
        else if (aName == u"lt"_ustr)
            aOut.append(u'<');
        else if (aName == u"gt"_ustr)
            aOut.append(u'>');
        else if (aName == u"quot"_ustr)
            aOut.append(u'"');
        else if (aName == u"apos"_ustr)
            aOut.append(u'\'');
        else if (aName == u"nbsp"_ustr)
            aOut.append(sal_Unicode(0x00A0));
        else if (aName.startsWith(u"#"_ustr))
        {
            bool bValid = aName.getLength() > 1;
            sal_Int32 nPos = 1;
            int nBase = 10;
            if (bValid && (aName[1] == u'x' || aName[1] == u'X'))
            {
                nBase = 16;
                nPos = 2;
                bValid = aName.getLength() > 2;
            }
            for (sal_Int32 k = nPos; bValid && k < aName.getLength(); ++k)
            {
                const sal_Unicode c = aName[k];
                int nDigit = -1;
                if (c >= u'0' && c <= u'9')
                    nDigit = c - u'0';
                else if (nBase == 16 && c >= u'a' && c <= u'f')
                    nDigit = c - u'a' + 10;
                else if (nBase == 16 && c >= u'A' && c <= u'F')
                    nDigit = c - u'A' + 10;
                if (nDigit < 0)
                    bValid = false;
                else
                    nCode = nCode * nBase + static_cast<sal_uInt32>(nDigit);
            }
            if (bValid && nCode > 0 && nCode <= 0x10FFFF)
                AppendCodePoint(aOut, nCode);
            else
                bHandled = false;
        }
        else
            bHandled = false;
        if (bHandled)
            i = nSemi + 1;
        else
        {
            aOut.append(rText[i++]);
        }
    }
    return aOut.makeStringAndClear();
}

OUString MdAttributeToString(const MD_ATTRIBUTE& rAttr)
{
    if (!rAttr.text || rAttr.size == 0)
        return OUString();
    const OString aBytes(rAttr.text, static_cast<sal_Int32>(rAttr.size));
    return DecodeHtmlEntities(OStringToOUString(aBytes, RTL_TEXTENCODING_UTF8));
}

OUString EscapeHtmlAttr(const OUString& rText)
{
    OUStringBuffer aOut;
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        switch (rText[i])
        {
            case u'&':
                aOut.append("&amp;");
                break;
            case u'<':
                aOut.append("&lt;");
                break;
            case u'>':
                aOut.append("&gt;");
                break;
            case u'"':
                aOut.append("&quot;");
                break;
            default:
                aOut.append(rText[i]);
                break;
        }
    }
    return aOut.makeStringAndClear();
}

OUString ColorToHex(const Color& rColor)
{
    static const char aDigits[] = "0123456789abcdef";
    OUStringBuffer aOut(u"#"_ustr);
    auto addByte = [&](sal_uInt8 nValue)
    {
        aOut.append(static_cast<sal_Unicode>(aDigits[nValue >> 4]));
        aOut.append(static_cast<sal_Unicode>(aDigits[nValue & 0x0f]));
    };
    addByte(rColor.GetRed());
    addByte(rColor.GetGreen());
    addByte(rColor.GetBlue());
    return aOut.makeStringAndClear();
}

bool ParseHexColor(const OUString& rValue, Color& rColor)
{
    if (!rValue.startsWith(u"#"_ustr))
        return false;
    const OUString aHex = rValue.copy(1).trim();
    auto hexVal = [](sal_Unicode c) -> int
    {
        if (c >= u'0' && c <= u'9')
            return c - u'0';
        if (c >= u'a' && c <= u'f')
            return c - u'a' + 10;
        if (c >= u'A' && c <= u'F')
            return c - u'A' + 10;
        return -1;
    };
    if (aHex.getLength() == 3)
    {
        const int r = hexVal(aHex[0]);
        const int g = hexVal(aHex[1]);
        const int b = hexVal(aHex[2]);
        if (r < 0 || g < 0 || b < 0)
            return false;
        rColor = Color(static_cast<sal_uInt8>(r * 17), static_cast<sal_uInt8>(g * 17),
                       static_cast<sal_uInt8>(b * 17));
        return true;
    }
    if (aHex.getLength() == 6)
    {
        int a[6];
        for (int i = 0; i < 6; ++i)
        {
            a[i] = hexVal(aHex[i]);
            if (a[i] < 0)
                return false;
        }
        rColor = Color(static_cast<sal_uInt8>(a[0] * 16 + a[1]),
                       static_cast<sal_uInt8>(a[2] * 16 + a[3]),
                       static_cast<sal_uInt8>(a[4] * 16 + a[5]));
        return true;
    }
    return false;
}

void ParseCssColor(const OUString& rValue, Color& rColor)
{
    const OUString aValue = rValue.trim();
    const OUString aLower = aValue.toAsciiLowerCase();
    if (aLower == u"transparent"_ustr || aLower == u"auto"_ustr || aLower == u"inherit"_ustr)
    {
        rColor = COL_AUTO;
        return;
    }
    Color aColor;
    if (ParseHexColor(aValue, aColor))
    {
        rColor = aColor;
        return;
    }
    if (aLower == u"black"_ustr)
        rColor = Color(0, 0, 0);
    else if (aLower == u"white"_ustr)
        rColor = Color(255, 255, 255);
    else if (aLower == u"red"_ustr)
        rColor = Color(255, 0, 0);
    else if (aLower == u"green"_ustr)
        rColor = Color(0, 128, 0);
    else if (aLower == u"blue"_ustr)
        rColor = Color(0, 0, 255);
    else if (aLower == u"gray"_ustr || aLower == u"grey"_ustr)
        rColor = Color(128, 128, 128);
    else if (aLower == u"yellow"_ustr)
        rColor = Color(255, 255, 0);
}

sal_Int32 ParseCssFontSize(const OUString& rValue)
{
    const OUString aValue = rValue.trim().toAsciiLowerCase();
    OUString aNumber;
    sal_Int32 i = 0;
    while (i < aValue.getLength()
           && ((aValue[i] >= u'0' && aValue[i] <= u'9') || aValue[i] == u'.'))
        aNumber += OUString(aValue[i++]);
    if (aNumber.isEmpty())
        return 0;
    const double fValue = aNumber.toDouble();
    double fPt = fValue;
    const OUString aUnit = aValue.copy(i).trim();
    if (aUnit == u"px"_ustr)
        fPt = fValue * 0.75;
    else if (!aUnit.isEmpty() && aUnit != u"pt"_ustr)
        return 0;
    const sal_Int32 nPt = static_cast<sal_Int32>(fPt + 0.5);
    if (nPt < 4 || nPt > 200)
        return 0;
    return nPt;
}

OUString StripQuotes(const OUString& rText)
{
    OUString aText = rText.trim();
    if (aText.getLength() >= 2
        && ((aText[0] == u'\'' && aText[aText.getLength() - 1] == u'\'')
            || (aText[0] == u'"' && aText[aText.getLength() - 1] == u'"')))
        return aText.copy(1, aText.getLength() - 2);
    return aText;
}

void ParseCssStyle(const OUString& rStyle, CharState& rState)
{
    sal_Int32 nPos = 0;
    while (nPos < rStyle.getLength())
    {
        sal_Int32 nSemi = rStyle.indexOf(u';', nPos);
        if (nSemi < 0)
            nSemi = rStyle.getLength();
        const OUString aDecl = rStyle.copy(nPos, nSemi - nPos);
        nPos = nSemi + 1;
        const sal_Int32 nColon = aDecl.indexOf(u':');
        if (nColon < 0)
            continue;
        const OUString aProp = aDecl.copy(0, nColon).trim().toAsciiLowerCase();
        const OUString aValue = aDecl.copy(nColon + 1).trim();
        if (aProp == u"color"_ustr)
            ParseCssColor(aValue, rState.aTextColor);
        else if (aProp == u"background-color"_ustr || aProp == u"background"_ustr)
            ParseCssColor(aValue, rState.aBackgroundColor);
        else if (aProp == u"font-family"_ustr)
            rState.sFontFamily = StripQuotes(aValue);
        else if (aProp == u"font-size"_ustr)
        {
            const sal_Int32 nPt = ParseCssFontSize(aValue);
            if (nPt > 0)
                rState.nFontSizePt = nPt;
        }
        else if (aProp == u"font-weight"_ustr)
        {
            const OUString aLower = aValue.toAsciiLowerCase();
            if (aLower == u"normal"_ustr || aLower == u"lighter"_ustr)
                rState.bBold = false;
            else if (aLower == u"bold"_ustr || aLower == u"bolder"_ustr)
                rState.bBold = true;
            else
            {
                const sal_Int32 nWeight = aLower.toInt32();
                if (nWeight > 0)
                    rState.bBold = nWeight >= 600;
            }
        }
        else if (aProp == u"font-style"_ustr)
        {
            const OUString aLower = aValue.toAsciiLowerCase();
            rState.bItalic = aLower != u"normal"_ustr;
        }
        else if (aProp == u"text-decoration"_ustr || aProp == u"text-decoration-line"_ustr)
        {
            const OUString aLower = aValue.toAsciiLowerCase();
            if (aLower.indexOf(u"underline"_ustr) >= 0)
                rState.bUnderline = true;
            if (aLower.indexOf(u"line-through"_ustr) >= 0)
                rState.bStrike = true;
        }
    }
}

std::vector<std::pair<OUString, OUString>> ParseHtmlAttributes(const OUString& rText)
{
    std::vector<std::pair<OUString, OUString>> aAttrs;
    sal_Int32 i = 0;
    const sal_Int32 nLen = rText.getLength();
    while (i < nLen)
    {
        while (i < nLen && (rText[i] == u' ' || rText[i] == u'\t' || rText[i] == u'\n'
                            || rText[i] == u'\r'))
            ++i;
        if (i >= nLen || rText[i] == u'/')
            break;
        const sal_Int32 nStart = i;
        while (i < nLen && rText[i] != u'=' && rText[i] != u' ' && rText[i] != u'\t'
               && rText[i] != u'\n' && rText[i] != u'\r' && rText[i] != u'/')
            ++i;
        const OUString aName = rText.copy(nStart, i - nStart).toAsciiLowerCase();
        while (i < nLen && (rText[i] == u' ' || rText[i] == u'\t' || rText[i] == u'\n'
                            || rText[i] == u'\r'))
            ++i;
        OUString aValue;
        if (i < nLen && rText[i] == u'=')
        {
            ++i;
            while (i < nLen && (rText[i] == u' ' || rText[i] == u'\t'))
                ++i;
            if (i < nLen && (rText[i] == u'"' || rText[i] == u'\''))
            {
                const sal_Unicode cQuote = rText[i++];
                const sal_Int32 nValueStart = i;
                while (i < nLen && rText[i] != cQuote)
                    ++i;
                aValue = rText.copy(nValueStart, i - nValueStart);
                if (i < nLen)
                    ++i;
            }
            else
            {
                const sal_Int32 nValueStart = i;
                while (i < nLen && rText[i] != u' ' && rText[i] != u'\t' && rText[i] != u'\n'
                       && rText[i] != u'\r' && rText[i] != u'>')
                    ++i;
                aValue = rText.copy(nValueStart, i - nValueStart);
            }
        }
        if (!aName.isEmpty())
            aAttrs.emplace_back(aName, DecodeHtmlEntities(aValue));
    }
    return aAttrs;
}

OUString GetHtmlAttr(const std::vector<std::pair<OUString, OUString>>& rAttrs,
                     const OUString& rName)
{
    for (const auto& [rKey, rValue] : rAttrs)
        if (rKey == rName)
            return rValue;
    return OUString();
}

class InlineParser
{
public:
    explicit InlineParser(const CharState& rBase)
        : maState(rBase)
    {
    }

    std::vector<ParsedRun> Run(const OUString& rText)
    {
        const OString aContent = OUStringToOString(rText, RTL_TEXTENCODING_UTF8);
        const OString aInput = OString("x") + aContent;
        MD_PARSER aParser{};
        aParser.abi_version = 0;
        aParser.flags = MD_FLAG_STRIKETHROUGH | MD_FLAG_NOHTMLBLOCKS
                        | MD_FLAG_NOINDENTEDCODEBLOCKS;
        aParser.enter_block = &InlineParser::EnterBlock;
        aParser.leave_block = &InlineParser::LeaveBlock;
        aParser.enter_span = &InlineParser::EnterSpan;
        aParser.leave_span = &InlineParser::LeaveSpan;
        aParser.text = &InlineParser::Text;
        md_parse(aInput.getStr(), static_cast<MD_SIZE>(aInput.getLength()), &aParser, this);
        ConsumeImageAttributes(maRuns);
        return std::move(maRuns);
    }

private:
    struct TagFrame
    {
        OUString aName;
        CharState aSaved;
    };

    static int EnterBlock(MD_BLOCKTYPE, void*, void*) { return 0; }
    static int LeaveBlock(MD_BLOCKTYPE, void*, void*) { return 0; }

    static int EnterSpan(MD_SPANTYPE eType, void* pDetail, void* pData)
    {
        auto* pSelf = static_cast<InlineParser*>(pData);
        switch (eType)
        {
            case MD_SPAN_EM:
                pSelf->PushTag(u"em"_ustr);
                pSelf->maState.bItalic = true;
                break;
            case MD_SPAN_STRONG:
                pSelf->PushTag(u"strong"_ustr);
                pSelf->maState.bBold = true;
                break;
            case MD_SPAN_DEL:
                pSelf->PushTag(u"del"_ustr);
                pSelf->maState.bStrike = true;
                break;
            case MD_SPAN_U:
                pSelf->PushTag(u"u"_ustr);
                pSelf->maState.bUnderline = true;
                break;
            case MD_SPAN_CODE:
                pSelf->PushTag(u"_ustrcode"_ustr);
                pSelf->maState.sFontFamily = u"Liberation Mono"_ustr;
                break;
            case MD_SPAN_A:
            {
                const auto* pADetail = static_cast<const MD_SPAN_A_DETAIL*>(pDetail);
                if (pSelf->mnLinkDepth == 0)
                {
                    pSelf->maLinkTarget = MdAttributeToString(pADetail->href);
                    pSelf->maLinkFormat = pSelf->maState;
                    pSelf->maLinkText.clear();
                }
                ++pSelf->mnLinkDepth;
                break;
            }
            case MD_SPAN_IMG:
            {
                const auto* pImgDetail = static_cast<const MD_SPAN_IMG_DETAIL*>(pDetail);
                if (pSelf->mnImageDepth == 0)
                {
                    pSelf->maImagePath = MdAttributeToString(pImgDetail->src);
                    pSelf->maImageAlt.clear();
                    pSelf->maImageFormat = pSelf->maState;
                }
                ++pSelf->mnImageDepth;
                break;
            }
            default:
                break;
        }
        return 0;
    }

    static int LeaveSpan(MD_SPANTYPE eType, void*, void* pData)
    {
        auto* pSelf = static_cast<InlineParser*>(pData);
        switch (eType)
        {
            case MD_SPAN_EM:
            case MD_SPAN_STRONG:
            case MD_SPAN_DEL:
            case MD_SPAN_U:
            case MD_SPAN_CODE:
                pSelf->PopTag();
                break;
            case MD_SPAN_A:
                if (pSelf->mnLinkDepth > 0)
                {
                    --pSelf->mnLinkDepth;
                    if (pSelf->mnLinkDepth == 0)
                    {
                        if (!pSelf->maLinkTarget.isEmpty())
                            pSelf->EmitField(ParsedRun::Kind::Link, pSelf->maLinkTarget,
                                             pSelf->maLinkText, pSelf->maLinkFormat);
                        else
                            pSelf->AppendText(pSelf->maLinkText);
                    }
                }
                break;
            case MD_SPAN_IMG:
                if (pSelf->mnImageDepth > 0)
                {
                    --pSelf->mnImageDepth;
                    if (pSelf->mnImageDepth == 0)
                    {
                        if (!pSelf->maImagePath.isEmpty())
                            pSelf->EmitField(ParsedRun::Kind::Image, pSelf->maImagePath,
                                             pSelf->maImageAlt, pSelf->maImageFormat);
                    }
                }
                break;
            default:
                break;
        }
        return 0;
    }

    static int Text(MD_TEXTTYPE eType, const MD_CHAR* pText, MD_SIZE nSize, void* pData)
    {
        auto* pSelf = static_cast<InlineParser*>(pData);
        if (!pText || nSize == 0)
            return 0;
        const OString aBytes(pText, static_cast<sal_Int32>(nSize));
        OUString aText = OStringToOUString(aBytes, RTL_TEXTENCODING_UTF8);
        if (eType == MD_TEXT_HTML)
        {
            pSelf->HandleHtml(aText);
            return 0;
        }
        if (pSelf->mbSkipSentinel)
        {
            if (!aText.isEmpty() && aText[0] == u'x')
                aText = aText.copy(1);
            pSelf->mbSkipSentinel = false;
            if (aText.isEmpty())
                return 0;
        }
        if (eType == MD_TEXT_ENTITY)
            aText = DecodeHtmlEntities(aText);
        else if (eType == MD_TEXT_NULLCHAR)
            aText = u"\uFFFD"_ustr;
        else if (eType == MD_TEXT_BR || eType == MD_TEXT_SOFTBR)
            aText = u" "_ustr;
        pSelf->AppendText(aText);
        return 0;
    }

    void PushTag(const OUString& rName) { maTagStack.push_back({ rName, maState }); }

    void PopTag()
    {
        if (maTagStack.empty())
            return;
        maState = maTagStack.back().aSaved;
        maTagStack.pop_back();
    }

    void CloseTag(const OUString& rName)
    {
        for (sal_Int32 i = static_cast<sal_Int32>(maTagStack.size()) - 1; i >= 0; --i)
        {
            if (maTagStack[i].aName == rName)
            {
                maState = maTagStack[i].aSaved;
                maTagStack.resize(static_cast<size_t>(i));
                return;
            }
        }
    }

    void AppendText(const OUString& rText)
    {
        if (rText.isEmpty())
            return;
        if (mnImageDepth > 0)
        {
            maImageAlt += rText;
            return;
        }
        if (mnLinkDepth > 0)
        {
            maLinkText += rText;
            return;
        }
        if (!maRuns.empty() && maRuns.back().eKind == ParsedRun::Kind::Text
            && maRuns.back().aState == maState)
            maRuns.back().aText += rText;
        else
        {
            ParsedRun aRun;
            aRun.eKind = ParsedRun::Kind::Text;
            aRun.aText = rText;
            aRun.aState = maState;
            maRuns.push_back(std::move(aRun));
        }
    }

    void EmitField(ParsedRun::Kind eKind, const OUString& rTarget, const OUString& rCaption,
                   const CharState& rState)
    {
        if (mnImageDepth > 0 || mnLinkDepth > 0)
            return;
        ParsedRun aRun;
        aRun.eKind = eKind;
        aRun.aTarget = rTarget;
        aRun.aCaption = rCaption;
        aRun.aState = rState;
        maRuns.push_back(std::move(aRun));
    }

    void HandleHtml(const OUString& rHtml)
    {
        sal_Int32 i = 0;
        const sal_Int32 nLen = rHtml.getLength();
        while (i < nLen)
        {
            const sal_Int32 nLt = rHtml.indexOf(u'<', i);
            if (nLt < 0)
            {
                AppendText(rHtml.copy(i));
                return;
            }
            if (nLt > i)
                AppendText(rHtml.copy(i, nLt - i));
            sal_Int32 nGt = nLt + 1;
            bool bInQuote = false;
            sal_Unicode cQuote = 0;
            while (nGt < nLen)
            {
                const sal_Unicode c = rHtml[nGt];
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
                ++nGt;
            }
            if (nGt >= nLen)
            {
                AppendText(rHtml.copy(i));
                return;
            }
            HandleTag(rHtml.copy(nLt + 1, nGt - nLt - 1));
            i = nGt + 1;
        }
    }

    void HandleTag(const OUString& rTagText)
    {
        OUString aTag = rTagText.trim();
        if (aTag.isEmpty() || aTag.startsWith(u"!"_ustr))
            return;
        bool bClosing = false;
        if (aTag.startsWith(u"/"_ustr))
        {
            bClosing = true;
            aTag = aTag.copy(1).trim();
        }
        bool bSelfClosing = false;
        if (aTag.endsWith(u"/"_ustr))
        {
            bSelfClosing = true;
            aTag = aTag.copy(0, aTag.getLength() - 1).trim();
        }
        sal_Int32 nNameEnd = 0;
        while (nNameEnd < aTag.getLength() && !IsSpaceChar(aTag[nNameEnd])
               && aTag[nNameEnd] != u'/')
            ++nNameEnd;
        const OUString aName = aTag.copy(0, nNameEnd).toAsciiLowerCase();
        if (aName.isEmpty())
            return;
        if (bClosing)
        {
            CloseTag(aName);
            return;
        }
        const OUString aRest = aTag.copy(nNameEnd);
        const auto aAttrs = ParseHtmlAttributes(aRest);
        if (aName == u"br"_ustr)
        {
            if (mnImageDepth == 0 && mnLinkDepth == 0)
                AppendText(u" "_ustr);
            return;
        }
        if (aName == u"img"_ustr)
        {
            const OUString aSrc = GetHtmlAttr(aAttrs, u"src"_ustr);
            if (!aSrc.isEmpty() && mnImageDepth == 0 && mnLinkDepth == 0)
            {
                const OUString aAlt = GetHtmlAttr(aAttrs, u"alt"_ustr);
                EmitField(ParsedRun::Kind::Image, aSrc, aAlt, maState);
                const sal_Int32 nWidth = GetHtmlAttr(aAttrs, u"width"_ustr).toInt32();
                if (!maRuns.empty() && maRuns.back().eKind == ParsedRun::Kind::Image)
                    maRuns.back().nWidthPx = std::max<sal_Int32>(0, nWidth);
            }
            return;
        }
        if (aName == u"hr"_ustr || aName == u"wbr"_ustr || aName == u"input"_ustr || aName == u"meta"_ustr
            || aName == u"link"_ustr)
            return;
        if (bSelfClosing)
            return;
        PushTag(aName);
        if (aName == u"u"_ustr)
            maState.bUnderline = true;
        else if (aName == u"s"_ustr || aName == u"del"_ustr || aName == u"strike"_ustr)
            maState.bStrike = true;
        else if (aName == u"sup"_ustr)
            maState.nEscapement = 1;
        else if (aName == u"sub"_ustr)
            maState.nEscapement = 2;
        else if (aName == u"b"_ustr || aName == u"strong"_ustr)
            maState.bBold = true;
        else if (aName == u"i"_ustr || aName == u"em"_ustr)
            maState.bItalic = true;
        else if (aName == u"span"_ustr)
            ParseCssStyle(GetHtmlAttr(aAttrs, u"style"_ustr), maState);
        else if (aName == u"a"_ustr)
        {
            const OUString aId = GetHtmlAttr(aAttrs, u"id"_ustr);
            if (!aId.isEmpty() && mnImageDepth == 0 && mnLinkDepth == 0)
            {
                ParsedRun aRun;
                aRun.eKind = ParsedRun::Kind::Anchor;
                aRun.aTarget = aId;
                aRun.aState = maState;
                maRuns.push_back(std::move(aRun));
            }
        }
    }

    static void ConsumeImageAttributes(std::vector<ParsedRun>& rRuns)
    {
        size_t i = 0;
        while (i < rRuns.size())
        {
            if (rRuns[i].eKind == ParsedRun::Kind::Image && i + 1 < rRuns.size()
                && rRuns[i + 1].eKind == ParsedRun::Kind::Text
                && rRuns[i + 1].aText.startsWith(u"{"_ustr))
            {
                const OUString& rText = rRuns[i + 1].aText;
                const sal_Int32 nClose = rText.indexOf(u'}');
                if (nClose > 1)
                {
                    const OUString aAttrs = rText.copy(1, nClose - 1);
                    sal_Int32 nWidth = 0;
                    bool bHadWidth = false;
                    sal_Int32 nPos = 0;
                    while (nPos < aAttrs.getLength())
                    {
                        sal_Int32 nSpace = aAttrs.indexOf(u' ', nPos);
                        if (nSpace < 0)
                            nSpace = aAttrs.getLength();
                        const OUString aToken = aAttrs.copy(nPos, nSpace - nPos);
                        nPos = nSpace + 1;
                        if (aToken.startsWith(u"width="_ustr))
                        {
                            nWidth = std::max<sal_Int32>(0, aToken.copy(6).toInt32());
                            bHadWidth = true;
                        }
                    }
                    if (bHadWidth)
                    {
                        rRuns[i].nWidthPx = nWidth;
                        const OUString aRest = rText.copy(nClose + 1);
                        if (aRest.isEmpty())
                            rRuns.erase(rRuns.begin() + static_cast<std::ptrdiff_t>(i + 1));
                        else
                            rRuns[i + 1].aText = aRest;
                    }
                }
            }
            ++i;
        }
    }

    CharState maState;
    std::vector<ParsedRun> maRuns;
    std::vector<TagFrame> maTagStack;
    bool mbSkipSentinel = true;
    int mnLinkDepth = 0;
    OUString maLinkTarget;
    OUString maLinkText;
    CharState maLinkFormat;
    int mnImageDepth = 0;
    OUString maImagePath;
    OUString maImageAlt;
    CharState maImageFormat;
};

struct Directive
{
    bool bEmpty = false;
    bool bHasStyle = false;
    ParagraphStyle eStyle = ParagraphStyle::Normal;
    bool bHasList = false;
    ListKind eList = ListKind::None;
    bool bHasLevel = false;
    sal_Int16 nLevel = 0;
    bool bHasAlign = false;
    int nAlign = 0;
    bool bHasLeft = false;
    int nLeft = 0;
    bool bHasRight = false;
    int nRight = 0;
    bool bHasFirst = false;
    int nFirst = 0;
    bool bHasAbove = false;
    int nAbove = 0;
    bool bHasBelow = false;
    int nBelow = 0;
    bool bHasLineSpacing = false;
    int nLineSpacing = 100;

    void Merge(const Directive& rOther)
    {
        if (rOther.bHasStyle)
        {
            bHasStyle = true;
            eStyle = rOther.eStyle;
        }
        if (rOther.bHasList)
        {
            bHasList = true;
            eList = rOther.eList;
        }
        if (rOther.bHasLevel)
        {
            bHasLevel = true;
            nLevel = rOther.nLevel;
        }
        if (rOther.bHasAlign)
        {
            bHasAlign = true;
            nAlign = rOther.nAlign;
        }
        if (rOther.bHasLeft)
        {
            bHasLeft = true;
            nLeft = rOther.nLeft;
        }
        if (rOther.bHasRight)
        {
            bHasRight = true;
            nRight = rOther.nRight;
        }
        if (rOther.bHasFirst)
        {
            bHasFirst = true;
            nFirst = rOther.nFirst;
        }
        if (rOther.bHasAbove)
        {
            bHasAbove = true;
            nAbove = rOther.nAbove;
        }
        if (rOther.bHasBelow)
        {
            bHasBelow = true;
            nBelow = rOther.nBelow;
        }
        if (rOther.bHasLineSpacing)
        {
            bHasLineSpacing = true;
            nLineSpacing = rOther.nLineSpacing;
        }
    }
};

bool ParseStyleName(const OUString& rValue, ParagraphStyle& rStyle)
{
    const OUString aValue = rValue.toAsciiLowerCase();
    if (aValue == u"normal"_ustr)
        rStyle = ParagraphStyle::Normal;
    else if (aValue == u"h1"_ustr || aValue == u"heading1"_ustr)
        rStyle = ParagraphStyle::Heading1;
    else if (aValue == u"h2"_ustr || aValue == u"heading2"_ustr)
        rStyle = ParagraphStyle::Heading2;
    else if (aValue == u"h3"_ustr || aValue == u"heading3"_ustr)
        rStyle = ParagraphStyle::Heading3;
    else if (aValue == u"quote"_ustr)
        rStyle = ParagraphStyle::Quote;
    else if (aValue == u"code"_ustr)
        rStyle = ParagraphStyle::Code;
    else
        return false;
    return true;
}

OUString StyleName(ParagraphStyle eStyle)
{
    switch (eStyle)
    {
        case ParagraphStyle::Heading1:
            return u"h1"_ustr;
        case ParagraphStyle::Heading2:
            return u"h2"_ustr;
        case ParagraphStyle::Heading3:
            return u"h3"_ustr;
        case ParagraphStyle::Quote:
            return u"quote"_ustr;
        case ParagraphStyle::Code:
            return u"code"_ustr;
        case ParagraphStyle::Normal:
            break;
    }
    return u"normal"_ustr;
}

bool ParseDirective(const OUString& rTrimmed, Directive& rOut)
{
    if (rTrimmed.getLength() < 2 || !rTrimmed.startsWith(u"{"_ustr) || !rTrimmed.endsWith(u"}"_ustr))
        return false;
    const OUString aInner = rTrimmed.copy(1, rTrimmed.getLength() - 2);
    Directive aDir;
    bool bAny = false;
    sal_Int32 nPos = 0;
    while (nPos < aInner.getLength())
    {
        while (nPos < aInner.getLength() && IsSpaceChar(aInner[nPos]))
            ++nPos;
        sal_Int32 nEnd = nPos;
        while (nEnd < aInner.getLength() && !IsSpaceChar(aInner[nEnd]))
            ++nEnd;
        if (nEnd == nPos)
            break;
        const OUString aToken = aInner.copy(nPos, nEnd - nPos);
        nPos = nEnd;
        if (aToken == u"empty"_ustr)
        {
            aDir.bEmpty = true;
            bAny = true;
            continue;
        }
        const sal_Int32 nEq = aToken.indexOf(u'=');
        if (nEq <= 0)
            continue;
        const OUString aKey = aToken.copy(0, nEq).toAsciiLowerCase();
        const OUString aValue = aToken.copy(nEq + 1);
        if (aKey == u"style"_ustr)
        {
            ParagraphStyle eStyle;
            if (ParseStyleName(aValue, eStyle))
            {
                aDir.bHasStyle = true;
                aDir.eStyle = eStyle;
                bAny = true;
            }
        }
        else if (aKey == u"list"_ustr)
        {
            const OUString aLower = aValue.toAsciiLowerCase();
            aDir.bHasList = true;
            if (aLower == u"bullet"_ustr)
                aDir.eList = ListKind::Bullet;
            else if (aLower == u"numbered"_ustr)
                aDir.eList = ListKind::Numbered;
            else
                aDir.eList = ListKind::None;
            bAny = true;
        }
        else if (aKey == u"level"_ustr)
        {
            aDir.bHasLevel = true;
            aDir.nLevel = static_cast<sal_Int16>(
                std::clamp<sal_Int32>(aValue.toInt32(), 0, 8));
            bAny = true;
        }
        else if (aKey == u"align"_ustr)
        {
            const OUString aLower = aValue.toAsciiLowerCase();
            int nAlign = -1;
            if (aLower == u"left"_ustr || aLower == u"0"_ustr)
                nAlign = 0;
            else if (aLower == u"center"_ustr || aLower == u"centre"_ustr || aLower == u"1"_ustr)
                nAlign = 1;
            else if (aLower == u"right"_ustr || aLower == u"2"_ustr)
                nAlign = 2;
            else if (aLower == u"justify"_ustr || aLower == u"3"_ustr)
                nAlign = 3;
            if (nAlign >= 0)
            {
                aDir.bHasAlign = true;
                aDir.nAlign = nAlign;
                bAny = true;
            }
        }
        else if (aKey == u"indent-left"_ustr || aKey == u"indent-right"_ustr || aKey == u"indent-first"_ustr
                 || aKey == u"space-before"_ustr || aKey == u"space-after"_ustr
                 || aKey == u"line-spacing"_ustr)
        {
            const sal_Int32 nValue = aValue.toInt32();
            if (aKey == u"indent-left"_ustr)
            {
                aDir.bHasLeft = true;
                aDir.nLeft = nValue;
            }
            else if (aKey == u"indent-right"_ustr)
            {
                aDir.bHasRight = true;
                aDir.nRight = nValue;
            }
            else if (aKey == u"indent-first"_ustr)
            {
                aDir.bHasFirst = true;
                aDir.nFirst = nValue;
            }
            else if (aKey == u"space-before"_ustr)
            {
                aDir.bHasAbove = true;
                aDir.nAbove = nValue;
            }
            else if (aKey == u"space-after"_ustr)
            {
                aDir.bHasBelow = true;
                aDir.nBelow = nValue;
            }
            else
            {
                aDir.bHasLineSpacing = true;
                aDir.nLineSpacing = nValue;
            }
            bAny = true;
        }
    }
    if (!bAny)
        return false;
    rOut = aDir;
    return true;
}

std::vector<OUString> SplitLines(const OUString& rText)
{
    std::vector<OUString> aLines;
    if (rText.isEmpty())
        return aLines;
    sal_Int32 nStart = 0;
    const sal_Int32 nLen = rText.getLength();
    for (sal_Int32 i = 0; i < nLen; ++i)
    {
        if (rText[i] == u'\n' || rText[i] == u'\r')
        {
            aLines.push_back(rText.copy(nStart, i - nStart));
            if (rText[i] == u'\r' && i + 1 < nLen && rText[i + 1] == u'\n')
                ++i;
            nStart = i + 1;
        }
    }
    if (nStart <= nLen)
        aLines.push_back(rText.copy(nStart));
    return aLines;
}

sal_Int32 LeadingIndent(const OUString& rLine, sal_Int32* pPos = nullptr, bool* pTooIndented = nullptr)
{
    sal_Int32 nCols = 0;
    sal_Int32 i = 0;
    while (i < rLine.getLength())
    {
        if (rLine[i] == u' ')
            ++nCols;
        else if (rLine[i] == u'\t')
            nCols += 4;
        else
            break;
        ++i;
    }
    if (pPos)
        *pPos = i;
    if (pTooIndented)
        *pTooIndented = nCols > 3;
    return nCols;
}

bool IsHorizontalRuleLine(const OUString& rLine)
{
    sal_Int32 nPos = 0;
    bool bTooIndented = false;
    LeadingIndent(rLine, &nPos, &bTooIndented);
    if (bTooIndented)
        return false;
    sal_Unicode cMark = 0;
    sal_Int32 nCount = 0;
    for (sal_Int32 i = nPos; i < rLine.getLength(); ++i)
    {
        const sal_Unicode c = rLine[i];
        if (c == u' ' || c == u'\t')
            continue;
        if (c != u'-' && c != u'*' && c != u'_')
            return false;
        if (cMark == 0)
            cMark = c;
        else if (c != cMark)
            return false;
        ++nCount;
    }
    return nCount >= 3;
}

bool IsFenceStart(const OUString& rLine, sal_Unicode& rChar, sal_Int32& rCount)
{
    sal_Int32 nPos = 0;
    bool bTooIndented = false;
    LeadingIndent(rLine, &nPos, &bTooIndented);
    if (bTooIndented || nPos >= rLine.getLength())
        return false;
    const sal_Unicode c = rLine[nPos];
    if (c != u'`' && c != u'~')
        return false;
    sal_Int32 nCount = 0;
    while (nPos + nCount < rLine.getLength() && rLine[nPos + nCount] == c)
        ++nCount;
    if (nCount < 3)
        return false;
    rChar = c;
    rCount = nCount;
    return true;
}

bool IsFenceClose(const OUString& rLine, sal_Unicode cFence, sal_Int32 nMinCount)
{
    sal_Int32 nPos = 0;
    bool bTooIndented = false;
    LeadingIndent(rLine, &nPos, &bTooIndented);
    if (bTooIndented)
        return false;
    sal_Int32 nCount = 0;
    while (nPos + nCount < rLine.getLength() && rLine[nPos + nCount] == cFence)
        ++nCount;
    if (nCount < nMinCount)
        return false;
    const OUString aRest = rLine.copy(nPos + nCount).trim();
    return aRest.isEmpty();
}

bool ParseHeadingLine(const OUString& rLine, sal_Int32& rLevel, OUString& rContent)
{
    sal_Int32 nPos = 0;
    bool bTooIndented = false;
    LeadingIndent(rLine, &nPos, &bTooIndented);
    if (bTooIndented)
        return false;
    sal_Int32 nCount = 0;
    while (nPos + nCount < rLine.getLength() && rLine[nPos + nCount] == u'#'
           && nCount < 7)
        ++nCount;
    if (nCount == 0 || nCount > 6)
        return false;
    const sal_Int32 nAfter = nPos + nCount;
    if (nAfter < rLine.getLength() && rLine[nAfter] != u' ' && rLine[nAfter] != u'\t')
        return false;
    OUString aContent = rLine.copy(nAfter).trim();
    sal_Int32 nEnd = aContent.getLength();
    while (nEnd > 0 && aContent[nEnd - 1] == u'#')
        --nEnd;
    if (nEnd < aContent.getLength()
        && (nEnd == 0 || aContent[nEnd - 1] == u' ' || aContent[nEnd - 1] == u'\t'))
        aContent = aContent.copy(0, nEnd).trim();
    rLevel = nCount;
    rContent = aContent;
    return true;
}

bool IsQuoteLine(const OUString& rLine)
{
    sal_Int32 nPos = 0;
    bool bTooIndented = false;
    LeadingIndent(rLine, &nPos, &bTooIndented);
    return !bTooIndented && nPos < rLine.getLength() && rLine[nPos] == u'>';
}

OUString StripQuoteMarker(const OUString& rLine)
{
    sal_Int32 nPos = 0;
    LeadingIndent(rLine, &nPos);
    OUString aRest = rLine.copy(nPos + 1);
    if (aRest.startsWith(u" "_ustr) || aRest.startsWith(u"\t"_ustr))
        aRest = aRest.copy(1);
    return aRest;
}

bool ParseListMarker(const OUString& rLine, sal_Int32& rIndent, ListKind& rKind,
                     OUString& rContent)
{
    sal_Int32 nPos = 0;
    rIndent = LeadingIndent(rLine, &nPos);
    if (nPos >= rLine.getLength())
        return false;
    const sal_Unicode c = rLine[nPos];
    sal_Int32 nAfter = nPos;
    if (c == u'-' || c == u'*' || c == u'+')
    {
        if (nPos + 1 < rLine.getLength() && rLine[nPos + 1] != u' ' && rLine[nPos + 1] != u'\t')
            return false;
        nAfter = nPos + 1;
        rKind = ListKind::Bullet;
    }
    else if (c >= u'0' && c <= u'9')
    {
        sal_Int32 nDigits = 0;
        while (nPos + nDigits < rLine.getLength() && rLine[nPos + nDigits] >= u'0'
               && rLine[nPos + nDigits] <= u'9' && nDigits < 9)
            ++nDigits;
        if (nDigits == 0)
            return false;
        const sal_Int32 nDelim = nPos + nDigits;
        if (nDelim >= rLine.getLength()
            || (rLine[nDelim] != u'.' && rLine[nDelim] != u')'))
            return false;
        if (nDelim + 1 < rLine.getLength() && rLine[nDelim + 1] != u' '
            && rLine[nDelim + 1] != u'\t')
            return false;
        nAfter = nDelim + 1;
        rKind = ListKind::Numbered;
    }
    else
        return false;
    rContent = rLine.copy(nAfter).trim();
    return true;
}

class BlockParser
{
public:
    BlockParser(const OUString& rMarkdown, const OUString& rDefaultFontFamily)
        : mrDefaultFontFamily(rDefaultFontFamily)
        , maLines(SplitLines(rMarkdown))
    {
    }

    std::vector<ParsedPara> Parse()
    {
        while (mnPos < maLines.size())
        {
            const OUString aLine = maLines[mnPos];
            if (aLine.trim().isEmpty())
            {
                ++mnPos;
                continue;
            }
            Directive aOwn;
            if (ParseDirective(aLine.trim(), aOwn))
            {
                HandleDirective(aOwn);
                continue;
            }
            sal_Unicode cFence = 0;
            sal_Int32 nFence = 0;
            if (IsFenceStart(aLine, cFence, nFence))
            {
                ParseFence(cFence, nFence);
                continue;
            }
            if (IsHorizontalRuleLine(aLine))
            {
                ResetList();
                ParsedPara aPara;
                aPara.bHorizontalRule = true;
                aPara.aFormat = DefaultParagraphFormat(ParagraphStyle::Normal);
                maOut.push_back(std::move(aPara));
                ClearPending();
                ++mnPos;
                continue;
            }
            sal_Int32 nLevel = 0;
            OUString aContent;
            if (ParseHeadingLine(aLine, nLevel, aContent))
            {
                ResetList();
                const ParagraphStyle eSyntax = nLevel <= 1   ? ParagraphStyle::Heading1
                                               : nLevel == 2 ? ParagraphStyle::Heading2
                                                             : ParagraphStyle::Heading3;
                maOut.push_back(MakePara(eSyntax, ListKind::None, 0, aContent));
                ClearPending();
                ++mnPos;
                continue;
            }
            if (IsQuoteLine(aLine))
            {
                ParseQuote();
                continue;
            }
            sal_Int32 nIndent = 0;
            ListKind eList = ListKind::None;
            OUString aListContent;
            if (ParseListMarker(aLine, nIndent, eList, aListContent))
            {
                ParseListItem(nIndent, eList, aListContent);
                continue;
            }
            if (mbInList && !maOut.empty() && maOut.back().eList != ListKind::None
                && LeadingIndent(aLine) > mnLastListIndent && !IsBlockStarter(aLine))
            {
                maOut.back().aRaw += u" "_ustr + aLine.trim();
                ++mnPos;
                continue;
            }
            ResetList();
            ParseParagraph();
        }
        if (maOut.empty())
        {
            ParsedPara aPara;
            aPara.aFormat = DefaultParagraphFormat(ParagraphStyle::Normal);
            maOut.push_back(std::move(aPara));
        }
        FinalizeRuns();
        return std::move(maOut);
    }

private:
    bool IsBlockStarter(const OUString& rLine)
    {
        const OUString aTrimmed = rLine.trim();
        if (aTrimmed.isEmpty())
            return true;
        Directive aTemp;
        if (ParseDirective(aTrimmed, aTemp))
            return true;
        sal_Unicode cFence = 0;
        sal_Int32 nFence = 0;
        if (IsFenceStart(rLine, cFence, nFence))
            return true;
        if (IsHorizontalRuleLine(rLine))
            return true;
        sal_Int32 nLevel = 0;
        OUString aContent;
        if (ParseHeadingLine(rLine, nLevel, aContent))
            return true;
        if (IsQuoteLine(rLine))
            return true;
        sal_Int32 nIndent = 0;
        ListKind eKind = ListKind::None;
        OUString aListContent;
        if (ParseListMarker(rLine, nIndent, eKind, aListContent))
            return true;
        return false;
    }

    void ResetList()
    {
        mbInList = false;
        maListIndents.clear();
        mnLastListIndent = 0;
    }

    void ClearPending()
    {
        mbHasPending = false;
        maPending = Directive();
    }

    void HandleDirective(const Directive& rDirective)
    {
        if (rDirective.bEmpty)
        {
            Directive aCombined = mbHasPending ? maPending : Directive();
            aCombined.Merge(rDirective);
            maPending = aCombined;
            mbHasPending = true;
            ParsedPara aPara = MakePara(ParagraphStyle::Normal, ListKind::None, 0, OUString());
            maOut.push_back(std::move(aPara));
            ClearPending();
            ResetList();
            ++mnPos;
            return;
        }
        if (mbHasPending)
            maPending.Merge(rDirective);
        else
        {
            maPending = rDirective;
            mbHasPending = true;
        }
        ++mnPos;
    }

    ParsedPara MakePara(ParagraphStyle eSyntaxStyle, ListKind eSyntaxList,
                        sal_Int16 nSyntaxLevel, const OUString& rRaw)
    {
        Directive aDir;
        if (mbHasPending)
            aDir = maPending;
        ParagraphStyle eStyle = aDir.bHasStyle ? aDir.eStyle : eSyntaxStyle;
        ListKind eList = aDir.bHasList ? aDir.eList : eSyntaxList;
        sal_Int16 nLevel = aDir.bHasLevel ? aDir.nLevel : nSyntaxLevel;
        ParsedPara aPara;
        aPara.eStyle = eStyle;
        aPara.eList = eList;
        aPara.nLevel = std::clamp<sal_Int16>(nLevel, 0, 8);
        aPara.aRaw = rRaw;
        aPara.aFormat = DefaultParagraphFormat(eStyle);
        if (aDir.bHasAlign)
            aPara.aFormat.nAlign = std::clamp(aDir.nAlign, 0, 3);
        if (aDir.bHasLeft)
            aPara.aFormat.nLeftIndentPt = std::max(0, aDir.nLeft);
        if (aDir.bHasRight)
            aPara.aFormat.nRightIndentPt = std::max(0, aDir.nRight);
        if (aDir.bHasFirst)
            aPara.aFormat.nFirstLineIndentPt = aDir.nFirst;
        if (aDir.bHasAbove)
            aPara.aFormat.nSpaceAbovePt = std::max(0, aDir.nAbove);
        if (aDir.bHasBelow)
            aPara.aFormat.nSpaceBelowPt = std::max(0, aDir.nBelow);
        if (aDir.bHasLineSpacing)
            aPara.aFormat.nLineSpacingPct = std::clamp(aDir.nLineSpacing, 50, 300);
        return aPara;
    }

    void ParseFence(sal_Unicode cFence, sal_Int32 nFence)
    {
        ResetList();
        OUString aFenceInfo;
        if (mnPos < maLines.size())
        {
            sal_Int32 nInfoPos = 0;
            LeadingIndent(maLines[mnPos], &nInfoPos);
            aFenceInfo = maLines[mnPos].copy(nInfoPos + nFence).trim();
        }
        ++mnPos;
        std::vector<OUString> aCodeLines;
        while (mnPos < maLines.size())
        {
            if (IsFenceClose(maLines[mnPos], cFence, nFence))
            {
                ++mnPos;
                break;
            }
            aCodeLines.push_back(maLines[mnPos]);
            ++mnPos;
        }
        if (aCodeLines.empty())
            aCodeLines.push_back(OUString());
        bool bFirst = true;
        for (const OUString& rCodeLine : aCodeLines)
        {
            if (bFirst)
            {
                ParsedPara aPara = MakePara(ParagraphStyle::Code, ListKind::None, 0, rCodeLine);
                aPara.eStyle = ParagraphStyle::Code;
                aPara.bFromFence = true;
                aPara.aFenceInfo = aFenceInfo;
                maOut.push_back(std::move(aPara));
                ClearPending();
                bFirst = false;
            }
            else
            {
                ParsedPara aPara;
                aPara.eStyle = ParagraphStyle::Code;
                aPara.aRaw = rCodeLine;
                aPara.aFormat = DefaultParagraphFormat(ParagraphStyle::Code);
                aPara.bFromFence = true;
                aPara.aFenceInfo = aFenceInfo;
                maOut.push_back(std::move(aPara));
            }
        }
    }

    void ParseQuote()
    {
        ResetList();
        std::vector<OUString> aQuoteParas;
        OUString aCurrent;
        bool bHasCurrent = false;
        while (mnPos < maLines.size() && IsQuoteLine(maLines[mnPos]))
        {
            const OUString aRest = StripQuoteMarker(maLines[mnPos]);
            if (aRest.trim().isEmpty())
            {
                if (bHasCurrent)
                {
                    aQuoteParas.push_back(aCurrent);
                    aCurrent.clear();
                    bHasCurrent = false;
                }
                else if (!aQuoteParas.empty())
                    aQuoteParas.push_back(OUString());
                ++mnPos;
                continue;
            }
            if (bHasCurrent)
                aCurrent += u" "_ustr;
            aCurrent += aRest.trim();
            bHasCurrent = true;
            ++mnPos;
        }
        if (bHasCurrent)
            aQuoteParas.push_back(aCurrent);
        if (aQuoteParas.empty())
            aQuoteParas.push_back(OUString());
        bool bFirst = true;
        for (const OUString& rQuote : aQuoteParas)
        {
            if (bFirst)
            {
                maOut.push_back(MakePara(ParagraphStyle::Quote, ListKind::None, 0, rQuote));
                ClearPending();
                bFirst = false;
            }
            else
            {
                ParsedPara aPara;
                aPara.eStyle = ParagraphStyle::Quote;
                aPara.aRaw = rQuote;
                aPara.aFormat = DefaultParagraphFormat(ParagraphStyle::Quote);
                maOut.push_back(std::move(aPara));
            }
        }
    }

    void ParseListItem(sal_Int32 nIndent, ListKind eList, const OUString& rContent)
    {
        if (!mbInList)
        {
            mbInList = true;
            maListIndents.clear();
        }
        while (!maListIndents.empty() && nIndent < maListIndents.back())
            maListIndents.pop_back();
        if (maListIndents.empty() || nIndent > maListIndents.back())
            maListIndents.push_back(nIndent);
        const sal_Int16 nLevel = static_cast<sal_Int16>(
            std::clamp<sal_Int32>(static_cast<sal_Int32>(maListIndents.size()) - 1, 0, 8));
        maOut.push_back(MakePara(ParagraphStyle::Normal, eList, nLevel, rContent));
        ClearPending();
        mnLastListIndent = nIndent;
        ++mnPos;
    }

    void ParseParagraph()
    {
        OUString aText;
        bool bFirst = true;
        while (mnPos < maLines.size())
        {
            const OUString& rLine = maLines[mnPos];
            if (rLine.trim().isEmpty())
                break;
            if (!bFirst && IsBlockStarter(rLine))
                break;
            if (!bFirst)
                aText += u" "_ustr;
            aText += rLine.trim();
            bFirst = false;
            ++mnPos;
        }
        if (bFirst)
            ++mnPos;
        maOut.push_back(MakePara(ParagraphStyle::Normal, ListKind::None, 0, aText));
        ClearPending();
    }

    void FinalizeRuns()
    {
        for (ParsedPara& rPara : maOut)
        {
            if (rPara.bHorizontalRule)
                continue;
            if (rPara.eStyle == ParagraphStyle::Code)
            {
                ParsedRun aRun;
                aRun.eKind = ParsedRun::Kind::Text;
                aRun.aText = rPara.aRaw;
                aRun.aState = DefaultCharState(mrDefaultFontFamily, ParagraphStyle::Code);
                rPara.aRuns.push_back(std::move(aRun));
                continue;
            }
            InlineParser aParser(DefaultCharState(mrDefaultFontFamily, rPara.eStyle));
            rPara.aRuns = aParser.Run(rPara.aRaw);
        }
    }

    OUString mrDefaultFontFamily;
    std::vector<OUString> maLines;
    size_t mnPos = 0;
    std::vector<ParsedPara> maOut;
    Directive maPending;
    bool mbHasPending = false;
    bool mbInList = false;
    std::vector<sal_Int32> maListIndents;
    sal_Int32 mnLastListIndent = 0;
};

bool IsWordChar(sal_Unicode c)
{
    return c == u'_' || u_isalnum(static_cast<UChar32>(c));
}

OUString EscapeMarkdownText(const OUString& rText)
{
    OUStringBuffer aOut;
    const sal_Int32 nLen = rText.getLength();
    for (sal_Int32 i = 0; i < nLen; ++i)
    {
        const sal_Unicode c = rText[i];
        switch (c)
        {
            case u'\\':
            case u'*':
            case u'`':
            case u'~':
            case u'[':
            case u']':
            case u'<':
            case u'>':
            case u'|':
                aOut.append(u'\\');
                aOut.append(c);
                break;
            case u'_':
                if (i > 0 && i + 1 < nLen && IsWordChar(rText[i - 1])
                    && IsWordChar(rText[i + 1]))
                    aOut.append(c);
                else
                {
                    aOut.append(u'\\');
                    aOut.append(c);
                }
                break;
            case u'&':
            {
                bool bEntity = false;
                if (i + 1 < nLen && (rText[i + 1] == u'#' || IsAsciiLetter(rText[i + 1])))
                {
                    const sal_Int32 nSemi = rText.indexOf(u';', i + 1);
                    if (nSemi > i + 1 && nSemi - i <= 32)
                        bEntity = true;
                }
                if (bEntity)
                    aOut.append(u'\\');
                aOut.append(c);
                break;
            }
            default:
                aOut.append(c);
                break;
        }
    }
    return aOut.makeStringAndClear();
}

OUString EscapeLinkDestination(const OUString& rUrl)
{
    bool bAngle = false;
    for (sal_Int32 i = 0; i < rUrl.getLength(); ++i)
    {
        const sal_Unicode c = rUrl[i];
        if (c == u' ' || c == u'\t' || c == u'<' || c == u'>' || c == u'(' || c == u')')
        {
            bAngle = true;
            break;
        }
    }
    if (!bAngle)
        return rUrl;
    OUStringBuffer aOut(u"<"_ustr);
    for (sal_Int32 i = 0; i < rUrl.getLength(); ++i)
    {
        const sal_Unicode c = rUrl[i];
        if (c == u'<' || c == u'>')
            aOut.append(u'%');
        else
            aOut.append(c);
    }
    aOut.append(u">"_ustr);
    return aOut.makeStringAndClear();
}

OUString EscapeBlockLineStart(OUString rLine)
{
    if (rLine.isEmpty())
        return rLine;
    const sal_Unicode c = rLine[0];
    bool bEscape = false;
    if (c == u'#' || c == u'>' || c == u'{')
        bEscape = true;
    else if (c == u'-' || c == u'+')
    {
        if (rLine.getLength() == 1 || rLine[1] == u' ' || rLine[1] == u'\t'
            || rLine[1] == u'-' || rLine[1] == u'+')
            bEscape = true;
    }
    else if (c >= u'0' && c <= u'9')
    {
        sal_Int32 i = 0;
        while (i < rLine.getLength() && rLine[i] >= u'0' && rLine[i] <= u'9')
            ++i;
        if (i < rLine.getLength() && (rLine[i] == u'.' || rLine[i] == u')')
            && (i + 1 == rLine.getLength() || rLine[i + 1] == u' ' || rLine[i + 1] == u'\t'))
            return rLine.copy(0, i) + u"\\"_ustr + rLine.copy(i);
    }
    if (bEscape)
        return u"\\"_ustr + rLine;
    return rLine;
}

OUString DirectiveToString(const std::vector<std::pair<OUString, OUString>>& rAttrs, bool bEmpty)
{
    OUStringBuffer aBuf;
    if (bEmpty)
        aBuf.append("empty");
    for (const auto& [rKey, rValue] : rAttrs)
    {
        if (!aBuf.isEmpty())
            aBuf.append(u' ');
        aBuf.append(rKey);
        aBuf.append(u'=');
        aBuf.append(rValue);
    }
    return u"{"_ustr + aBuf.makeStringAndClear() + u"}"_ustr;
}

bool IsDefaultParagraphFormat(const ParagraphFormat& rFormat, ParagraphStyle eStyle)
{
    const ParagraphFormat aDefault = DefaultParagraphFormat(eStyle);
    return rFormat.nAlign == aDefault.nAlign && rFormat.nLeftIndentPt == aDefault.nLeftIndentPt
           && rFormat.nRightIndentPt == aDefault.nRightIndentPt
           && rFormat.nFirstLineIndentPt == aDefault.nFirstLineIndentPt
           && rFormat.nSpaceAbovePt == aDefault.nSpaceAbovePt
           && rFormat.nSpaceBelowPt == aDefault.nSpaceBelowPt
           && rFormat.nLineSpacingPct == aDefault.nLineSpacingPct;
}

OUString FormatSpanStyle(const CharState& rActual, const CharState& rDefault)
{
    OUStringBuffer aStyle;
    if (!rActual.bBold && rDefault.bBold)
        aStyle.append("font-weight:normal;");
    if (!rActual.bItalic && rDefault.bItalic)
        aStyle.append("font-style:normal;");
    if (!rActual.sFontFamily.isEmpty() && rActual.sFontFamily != rDefault.sFontFamily)
        aStyle.append(u"font-family:'"_ustr + EscapeHtmlAttr(rActual.sFontFamily) + u"';"_ustr);
    if (rActual.nFontSizePt != rDefault.nFontSizePt)
        aStyle.append(u"font-size:"_ustr + OUString::number(rActual.nFontSizePt) + u"pt;"_ustr);
    if (rActual.aTextColor != COL_AUTO)
        aStyle.append(u"color:"_ustr + ColorToHex(rActual.aTextColor) + u";"_ustr);
    if (rActual.aBackgroundColor != COL_AUTO)
        aStyle.append(u"background-color:"_ustr + ColorToHex(rActual.aBackgroundColor)
                      + u";"_ustr);
    return aStyle.makeStringAndClear();
}

OUString WrapFormatted(const OUString& rText, const CharState& rActual, const CharState& rDefault)
{
    if (rText.isEmpty())
        return rText;
    OUString aOpen;
    OUString aClose;
    const OUString aSpanStyle = FormatSpanStyle(rActual, rDefault);
    if (!aSpanStyle.isEmpty())
    {
        aOpen = u"<span style=\""_ustr + EscapeHtmlAttr(aSpanStyle) + u"\">"_ustr;
        aClose = u"</span>"_ustr;
    }
    if (rActual.bBold && !rDefault.bBold)
    {
        aOpen += u"**"_ustr;
        aClose = u"**"_ustr + aClose;
    }
    if (rActual.bItalic && !rDefault.bItalic)
    {
        aOpen += u"*"_ustr;
        aClose = u"*"_ustr + aClose;
    }
    if (rActual.bStrike)
    {
        aOpen += u"~~"_ustr;
        aClose = u"~~"_ustr + aClose;
    }
    if (rActual.bUnderline)
    {
        aOpen += u"<u>"_ustr;
        aClose = u"</u>"_ustr + aClose;
    }
    if (rActual.nEscapement == 1)
    {
        aOpen += u"<sup>"_ustr;
        aClose = u"</sup>"_ustr + aClose;
    }
    else if (rActual.nEscapement == 2)
    {
        aOpen += u"<sub>"_ustr;
        aClose = u"</sub>"_ustr + aClose;
    }
    return aOpen + rText + aClose;
}

struct FlatTextHelper
{
    static OUString Get(const ParsedPara& rPara)
    {
        OUStringBuffer aBuf;
        for (const ParsedRun& rRun : rPara.aRuns)
        {
            if (rRun.eKind == ParsedRun::Kind::Text)
                aBuf.append(rRun.aText);
            else if (rRun.eKind == ParsedRun::Kind::Link)
                aBuf.append(rRun.aCaption.isEmpty() ? rRun.aTarget : rRun.aCaption);
        }
        return aBuf.makeStringAndClear();
    }
};

OUString SerializeInlineRuns(const ParsedPara& rPara, const OUString& rDefaultFontFamily)
{
    const CharState aDefault = DefaultCharState(rDefaultFontFamily, rPara.eStyle);
    OUStringBuffer aOut;
    for (const ParsedRun& rRun : rPara.aRuns)
    {
        switch (rRun.eKind)
        {
            case ParsedRun::Kind::Anchor:
                aOut.append(u"<a id=\""_ustr + EscapeHtmlAttr(rRun.aTarget) + u"\"></a>"_ustr);
                break;
            case ParsedRun::Kind::Image:
            {
                OUString aText = u"!["_ustr + EscapeMarkdownText(rRun.aCaption) + u"]("_ustr
                                 + EscapeLinkDestination(rRun.aTarget) + u")"_ustr;
                if (rRun.nWidthPx > 0)
                    aText += u"{width="_ustr + OUString::number(rRun.nWidthPx) + u"}"_ustr;
                aOut.append(aText);
                break;
            }
            case ParsedRun::Kind::Link:
            {
                const OUString aLabel = rRun.aCaption.isEmpty() ? rRun.aTarget : rRun.aCaption;
                const OUString aText = u"["_ustr + EscapeMarkdownText(aLabel) + u"]("_ustr
                                       + EscapeLinkDestination(rRun.aTarget) + u")"_ustr;
                aOut.append(WrapFormatted(aText, rRun.aState, aDefault));
                break;
            }
            case ParsedRun::Kind::Text:
                aOut.append(WrapFormatted(EscapeMarkdownText(rRun.aText), rRun.aState, aDefault));
                break;
        }
    }
    return aOut.makeStringAndClear();
}

std::vector<ParsedPara> ParseMarkdown(const OUString& rMarkdown,
                                      const OUString& rDefaultFontFamily)
{
    BlockParser aParser(rMarkdown, rDefaultFontFamily);
    return aParser.Parse();
}

OUString SerializeMarkdown(const std::vector<ParsedPara>& rParas,
                           const OUString& rDefaultFontFamily)
{
    if (rParas.size() == 1 && !rParas.front().bHorizontalRule
        && rParas.front().eStyle == ParagraphStyle::Normal
        && rParas.front().eList == ListKind::None && rParas.front().aRuns.empty()
        && IsDefaultParagraphFormat(rParas.front().aFormat, ParagraphStyle::Normal))
        return OUString();
    std::vector<OUString> aBlocks;
    size_t nPara = 0;
    while (nPara < rParas.size())
    {
        const ParsedPara& rPara = rParas[nPara];
        if (rPara.bHorizontalRule)
        {
            aBlocks.push_back(u"---"_ustr);
            ++nPara;
            continue;
        }
        if (rPara.eList == ListKind::None && rPara.eStyle == ParagraphStyle::Code
            && IsDefaultParagraphFormat(rPara.aFormat, ParagraphStyle::Code))
        {
            size_t nRunEnd = nPara;
            sal_Int32 nMaxTicks = 0;
            while (nRunEnd < rParas.size())
            {
                const ParsedPara& rRun = rParas[nRunEnd];
                if (rRun.eList != ListKind::None || rRun.eStyle != ParagraphStyle::Code
                    || rRun.bHorizontalRule || rRun.aFenceInfo != rPara.aFenceInfo
                    || !IsDefaultParagraphFormat(rRun.aFormat, ParagraphStyle::Code))
                    break;
                const OUString aCodeText = FlatTextHelper::Get(rRun);
                sal_Int32 nTicks = 0;
                for (sal_Int32 k = 0; k < aCodeText.getLength(); ++k)
                {
                    if (aCodeText[k] == u'`')
                        ++nTicks;
                    else
                    {
                        nMaxTicks = std::max(nMaxTicks, nTicks);
                        nTicks = 0;
                    }
                }
                nMaxTicks = std::max(nMaxTicks, nTicks);
                ++nRunEnd;
            }
            const sal_Int32 nFenceLen = std::max<sal_Int32>(3, nMaxTicks + 1);
            OUString aFence;
            for (sal_Int32 i = 0; i < nFenceLen; ++i)
                aFence += u"`"_ustr;
            OUString aBlock = aFence + rPara.aFenceInfo;
            for (size_t p = nPara; p < nRunEnd; ++p)
            {
                aBlock += u"\n"_ustr;
                aBlock += FlatTextHelper::Get(rParas[p]);
            }
            aBlock += u"\n"_ustr + aFence;
            aBlocks.push_back(aBlock);
            nPara = nRunEnd;
            continue;
        }
        if (rPara.eList != ListKind::None)
        {
            OUString aBlock;
            std::vector<sal_Int32> aSimIndents;
            std::vector<ListKind> aLastKind(9, ListKind::None);
            std::vector<sal_Int32> aCounts(9, 0);
            bool bFirstItem = true;
            while (nPara < rParas.size())
            {
                const ParsedPara& rItem = rParas[nPara];
                if (rItem.eList == ListKind::None || rItem.bHorizontalRule)
                    break;
                const ParagraphStyle eItemStyle = rItem.eStyle;
                const sal_Int16 nItemLevel = rItem.nLevel;
                const ListKind eItemList = rItem.eList;
                const ParagraphFormat aItemFormat = rItem.aFormat;
                const ParagraphFormat aFormatDefault = DefaultParagraphFormat(eItemStyle);
                std::vector<std::pair<OUString, OUString>> aAttrs;
                if (eItemStyle != ParagraphStyle::Normal)
                    aAttrs.emplace_back(u"style"_ustr, StyleName(eItemStyle));

                const sal_Int32 nIndent = 4 * std::max<sal_Int32>(0, nItemLevel);
                while (!aSimIndents.empty() && nIndent < aSimIndents.back())
                    aSimIndents.pop_back();
                if (aSimIndents.empty() || nIndent > aSimIndents.back())
                    aSimIndents.push_back(nIndent);
                const sal_Int16 nInferred = static_cast<sal_Int16>(
                    std::clamp<sal_Int32>(static_cast<sal_Int32>(aSimIndents.size()) - 1, 0,
                                          8));
                if (nInferred != nItemLevel)
                    aAttrs.emplace_back(u"level"_ustr, OUString::number(nItemLevel));
                if (aItemFormat.nAlign != aFormatDefault.nAlign)
                    aAttrs.emplace_back(u"align"_ustr,
                                        aItemFormat.nAlign == 1   ? u"center"_ustr
                                        : aItemFormat.nAlign == 2 ? u"right"_ustr
                                        : aItemFormat.nAlign == 3 ? u"justify"_ustr
                                                                  : u"left"_ustr);
                if (aItemFormat.nSpaceAbovePt != aFormatDefault.nSpaceAbovePt)
                    aAttrs.emplace_back(u"space-before"_ustr,
                                        OUString::number(aItemFormat.nSpaceAbovePt));
                if (aItemFormat.nSpaceBelowPt != aFormatDefault.nSpaceBelowPt)
                    aAttrs.emplace_back(u"space-after"_ustr,
                                        OUString::number(aItemFormat.nSpaceBelowPt));
                if (aItemFormat.nLineSpacingPct != aFormatDefault.nLineSpacingPct)
                    aAttrs.emplace_back(u"line-spacing"_ustr,
                                        OUString::number(aItemFormat.nLineSpacingPct));
                if (!bFirstItem)
                    aBlock += u"\n"_ustr;
                if (!aAttrs.empty())
                    aBlock += DirectiveToString(aAttrs, false) + u"\n"_ustr;
                for (sal_Int32 i = 0; i < nIndent; ++i)
                    aBlock += u" "_ustr;
                const int nIdx = std::clamp<int>(nItemLevel, 0, 8);
                if (eItemList == ListKind::Bullet)
                {
                    aBlock += u"- "_ustr;
                    aLastKind[static_cast<size_t>(nIdx)] = ListKind::Bullet;
                }
                else
                {
                    if (aLastKind[static_cast<size_t>(nIdx)] == ListKind::Numbered)
                        ++aCounts[static_cast<size_t>(nIdx)];
                    else
                        aCounts[static_cast<size_t>(nIdx)] = 1;
                    aLastKind[static_cast<size_t>(nIdx)] = ListKind::Numbered;
                    aBlock += OUString::number(aCounts[static_cast<size_t>(nIdx)]) + u". "_ustr;
                }
                for (sal_Int32 i = nIdx + 1; i < 9; ++i)
                {
                    aLastKind[static_cast<size_t>(i)] = ListKind::None;
                    aCounts[static_cast<size_t>(i)] = 0;
                }
                aBlock += SerializeInlineRuns(rItem, rDefaultFontFamily);
                bFirstItem = false;
                ++nPara;
            }
            aBlocks.push_back(aBlock);
            continue;
        }

        const ParagraphStyle eStyle = rPara.eStyle;
        const ParagraphFormat aFormat = rPara.aFormat;
        const ParagraphFormat aDefault = DefaultParagraphFormat(eStyle);
        std::vector<std::pair<OUString, OUString>> aAttrs;
        if (aFormat.nAlign != aDefault.nAlign)
            aAttrs.emplace_back(u"align"_ustr,
                                aFormat.nAlign == 1   ? u"center"_ustr
                                : aFormat.nAlign == 2 ? u"right"_ustr
                                : aFormat.nAlign == 3 ? u"justify"_ustr
                                                      : u"left"_ustr);
        if (aFormat.nLeftIndentPt != aDefault.nLeftIndentPt)
            aAttrs.emplace_back(u"indent-left"_ustr, OUString::number(aFormat.nLeftIndentPt));
        if (aFormat.nRightIndentPt != aDefault.nRightIndentPt)
            aAttrs.emplace_back(u"indent-right"_ustr,
                                OUString::number(aFormat.nRightIndentPt));
        if (aFormat.nFirstLineIndentPt != aDefault.nFirstLineIndentPt)
            aAttrs.emplace_back(u"indent-first"_ustr,
                                OUString::number(aFormat.nFirstLineIndentPt));
        if (aFormat.nSpaceAbovePt != aDefault.nSpaceAbovePt)
            aAttrs.emplace_back(u"space-before"_ustr,
                                OUString::number(aFormat.nSpaceAbovePt));
        if (aFormat.nSpaceBelowPt != aDefault.nSpaceBelowPt)
            aAttrs.emplace_back(u"space-after"_ustr,
                                OUString::number(aFormat.nSpaceBelowPt));
        if (aFormat.nLineSpacingPct != aDefault.nLineSpacingPct)
            aAttrs.emplace_back(u"line-spacing"_ustr,
                                OUString::number(aFormat.nLineSpacingPct));

        const OUString aInline = SerializeInlineRuns(rPara, rDefaultFontFamily);
        if (eStyle == ParagraphStyle::Normal)
        {
            if (aInline.isEmpty())
            {
                aBlocks.push_back(DirectiveToString(aAttrs, true));
                ++nPara;
                continue;
            }
            OUString aBlock;
            if (!aAttrs.empty())
                aBlock += DirectiveToString(aAttrs, false) + u"\n"_ustr;
            aBlock += EscapeBlockLineStart(aInline);
            aBlocks.push_back(aBlock);
        }
        else if (eStyle == ParagraphStyle::Quote)
        {
            OUString aBlock;
            if (!aAttrs.empty())
                aBlock += DirectiveToString(aAttrs, false) + u"\n"_ustr;
            aBlock += aInline.isEmpty() ? u">"_ustr : u"> "_ustr + aInline;
            aBlocks.push_back(aBlock);
        }
        else if (eStyle == ParagraphStyle::Heading1 || eStyle == ParagraphStyle::Heading2
                 || eStyle == ParagraphStyle::Heading3)
        {
            const sal_Int32 nHash = eStyle == ParagraphStyle::Heading1   ? 1
                                    : eStyle == ParagraphStyle::Heading2 ? 2
                                                                         : 3;
            OUString aPrefix;
            for (sal_Int32 i = 0; i < nHash; ++i)
                aPrefix += u"#"_ustr;
            OUString aBlock;
            if (!aAttrs.empty())
                aBlock += DirectiveToString(aAttrs, false) + u"\n"_ustr;
            aBlock += aInline.isEmpty() ? aPrefix : aPrefix + u" "_ustr + aInline;
            aBlocks.push_back(aBlock);
        }
        else if (eStyle == ParagraphStyle::Code)
        {
            const OUString aCodeText = FlatTextHelper::Get(rPara);
            sal_Int32 nMaxTicks = 0;
            sal_Int32 nTicks = 0;
            for (sal_Int32 k = 0; k < aCodeText.getLength(); ++k)
            {
                if (aCodeText[k] == u'`')
                    ++nTicks;
                else
                {
                    nMaxTicks = std::max(nMaxTicks, nTicks);
                    nTicks = 0;
                }
            }
            nMaxTicks = std::max(nMaxTicks, nTicks);
            const sal_Int32 nFenceLen = std::max<sal_Int32>(3, nMaxTicks + 1);
            OUString aFence;
            for (sal_Int32 i = 0; i < nFenceLen; ++i)
                aFence += u"`"_ustr;
            OUString aBlock;
            if (!aAttrs.empty())
                aBlock += DirectiveToString(aAttrs, false) + u"\n"_ustr;
            OUString aOpening = aFence + rPara.aFenceInfo;
            aBlock += aOpening + u"\n"_ustr + aCodeText + u"\n"_ustr + aFence;
            aBlocks.push_back(aBlock);
        }
        ++nPara;
    }
    OUString aResult;
    for (size_t i = 0; i < aBlocks.size(); ++i)
    {
        if (i > 0)
            aResult += u"\n\n"_ustr;
        aResult += aBlocks[i];
    }
    if (!aResult.isEmpty())
        aResult += u"\n"_ustr;
    return aResult;
}

void EscapeHtmlTextTo(OUStringBuffer& rOut, const OUString& rText)
{
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        const sal_Unicode c = rText[i];
        switch (c)
        {
            case u'&':
                rOut.append("&amp;");
                break;
            case u'<':
                rOut.append("&lt;");
                break;
            case u'>':
                rOut.append("&gt;");
                break;
            case u'"':
                rOut.append("&quot;");
                break;
            case u'\n':
                rOut.append("<br>");
                break;
            default:
                rOut.append(c);
                break;
        }
    }
}

OUString ParagraphCss(const ParsedPara& rPara, bool bList)
{
    OUStringBuffer aStyle;
    switch (rPara.aFormat.nAlign)
    {
        case 1:
            aStyle.append("text-align:center;");
            break;
        case 2:
            aStyle.append("text-align:right;");
            break;
        case 3:
            aStyle.append("text-align:justify;");
            break;
        default:
            break;
    }
    if (!bList)
    {
        if (rPara.aFormat.nLeftIndentPt)
            aStyle.append(u"margin-left:"_ustr + OUString::number(rPara.aFormat.nLeftIndentPt)
                          + u"pt;"_ustr);
        if (rPara.aFormat.nRightIndentPt)
            aStyle.append(u"margin-right:"_ustr + OUString::number(rPara.aFormat.nRightIndentPt)
                          + u"pt;"_ustr);
        if (rPara.aFormat.nFirstLineIndentPt)
            aStyle.append(u"text-indent:"_ustr
                          + OUString::number(rPara.aFormat.nFirstLineIndentPt) + u"pt;"_ustr);
    }
    aStyle.append(u"margin-top:"_ustr + OUString::number(rPara.aFormat.nSpaceAbovePt) + u"pt;"_ustr);
    aStyle.append(u"margin-bottom:"_ustr + OUString::number(rPara.aFormat.nSpaceBelowPt)
                  + u"pt;"_ustr);
    return aStyle.makeStringAndClear();
}

void AppendInlineHtml(OUStringBuffer& rOut, const ParsedPara& rPara,
                      const std::function<OUString(const OUString&)>& rResolver)
{
    if (rPara.aRuns.empty())
    {
        rOut.append("<br>");
        return;
    }
    for (const ParsedRun& rRun : rPara.aRuns)
    {
        if (rRun.eKind == ParsedRun::Kind::Anchor)
        {
            rOut.append(u"<a id=\""_ustr + EscapeHtmlAttr(rRun.aTarget) + u"\"></a>"_ustr);
            continue;
        }
        if (rRun.eKind == ParsedRun::Kind::Image)
        {
            rOut.append(u"<img src=\""_ustr + EscapeHtmlAttr(rRun.aTarget) + u"\" alt=\""_ustr
                        + EscapeHtmlAttr(rRun.aCaption) + u"\""_ustr);
            if (rRun.nWidthPx > 0)
                rOut.append(u" width=\""_ustr + OUString::number(rRun.nWidthPx) + u"\""_ustr);
            rOut.append(u">"_ustr);
            continue;
        }
        const CharState& rState = rRun.aState;
        OUStringBuffer aStyle;
        if (rState.aTextColor != COL_AUTO)
            aStyle.append(u"color:"_ustr + ColorToHex(rState.aTextColor) + u";"_ustr);
        if (rState.aBackgroundColor != COL_AUTO)
            aStyle.append(u"background-color:"_ustr + ColorToHex(rState.aBackgroundColor)
                          + u";"_ustr);
        if (!rState.sFontFamily.isEmpty())
            aStyle.append(u"font-family:'"_ustr + EscapeHtmlAttr(rState.sFontFamily) + u"';"_ustr);
        if (rState.nFontSizePt > 0 && rState.nFontSizePt != 12)
            aStyle.append(u"font-size:"_ustr + OUString::number(rState.nFontSizePt) + u"pt;"_ustr);
        const OUString aStyleStr = aStyle.makeStringAndClear();
        if (!aStyleStr.isEmpty())
            rOut.append(u"<span style=\""_ustr + EscapeHtmlAttr(aStyleStr) + u"\">"_ustr);
        if (rState.bBold)
            rOut.append("<strong>");
        if (rState.bItalic)
            rOut.append("<em>");
        if (rState.bUnderline)
            rOut.append("<u>");
        if (rState.bStrike)
            rOut.append("<s>");
        if (rState.nEscapement == 1)
            rOut.append("<sup>");
        else if (rState.nEscapement == 2)
            rOut.append("<sub>");
        if (rRun.eKind == ParsedRun::Kind::Link)
        {
            const OUString aHref = rResolver ? rResolver(rRun.aTarget) : rRun.aTarget;
            const OUString aLabel = rRun.aCaption.isEmpty() ? rRun.aTarget : rRun.aCaption;
            rOut.append(u"<a href=\""_ustr + EscapeHtmlAttr(aHref) + u"\">"_ustr);
            EscapeHtmlTextTo(rOut, aLabel);
            rOut.append("</a>");
        }
        else
            EscapeHtmlTextTo(rOut, rRun.aText);
        if (rState.nEscapement == 2)
            rOut.append("</sub>");
        else if (rState.nEscapement == 1)
            rOut.append("</sup>");
        if (rState.bStrike)
            rOut.append("</s>");
        if (rState.bUnderline)
            rOut.append("</u>");
        if (rState.bItalic)
            rOut.append("</em>");
        if (rState.bBold)
            rOut.append("</strong>");
        if (!aStyleStr.isEmpty())
            rOut.append("</span>");
    }
}

OUString RenderHtml(const std::vector<ParsedPara>& rParas,
                    const std::function<OUString(const OUString&)>& rResolver)
{
    OUStringBuffer aHtml;
    struct ListFrame
    {
        ListKind eKind;
        sal_Int16 nLevel;
        bool bItemOpen;
    };
    std::vector<ListFrame> aLists;
    auto closeTopItem = [&]()
    {
        if (!aLists.empty() && aLists.back().bItemOpen)
        {
            aHtml.append("</li>");
            aLists.back().bItemOpen = false;
        }
    };
    auto closeAllLists = [&]()
    {
        while (!aLists.empty())
        {
            closeTopItem();
            aHtml.append(aLists.back().eKind == ListKind::Bullet ? "</ul>" : "</ol>");
            aLists.pop_back();
        }
    };

    for (const ParsedPara& rPara : rParas)
    {
        if (rPara.bHorizontalRule)
        {
            closeAllLists();
            aHtml.append("<hr>");
            continue;
        }
        if (rPara.eList != ListKind::None)
        {
            const ListKind eList = rPara.eList;
            const sal_Int16 nLevel = rPara.nLevel;
            while (!aLists.empty() && aLists.back().nLevel > nLevel)
            {
                closeTopItem();
                aHtml.append(aLists.back().eKind == ListKind::Bullet ? "</ul>" : "</ol>");
                aLists.pop_back();
            }
            if (!aLists.empty() && aLists.back().nLevel == nLevel
                && aLists.back().eKind != eList)
            {
                closeTopItem();
                aHtml.append(aLists.back().eKind == ListKind::Bullet ? "</ul>" : "</ol>");
                aLists.pop_back();
            }
            if (aLists.empty() || aLists.back().nLevel < nLevel)
            {
                aHtml.append(eList == ListKind::Bullet ? "<ul>" : "<ol>");
                aLists.push_back({ eList, nLevel, false });
            }
            else
                closeTopItem();
            aHtml.append("<li");
            const OUString aCss = ParagraphCss(rPara, true);
            if (!aCss.isEmpty())
                aHtml.append(u" style=\""_ustr + EscapeHtmlAttr(aCss) + u"\""_ustr);
            aHtml.append(">");
            aLists.back().bItemOpen = true;
            AppendInlineHtml(aHtml, rPara, rResolver);
            continue;
        }
        closeAllLists();

        if (rPara.aRuns.size() == 1 && rPara.aRuns.front().eKind == ParsedRun::Kind::Image
            && !rPara.aRuns.front().aCaption.isEmpty())
        {
            const ParsedRun& rImage = rPara.aRuns.front();
            aHtml.append("<figure><img src=\"");
            aHtml.append(EscapeHtmlAttr(rImage.aTarget));
            aHtml.append("\" alt=\"");
            aHtml.append(EscapeHtmlAttr(rImage.aCaption));
            aHtml.append("\"");
            if (rImage.nWidthPx > 0)
                aHtml.append(u" width=\""_ustr + OUString::number(rImage.nWidthPx) + u"\""_ustr);
            aHtml.append("><figcaption>");
            EscapeHtmlTextTo(aHtml, rImage.aCaption);
            aHtml.append("</figcaption></figure>");
            continue;
        }

        const char* pTag = "p";
        switch (rPara.eStyle)
        {
            case ParagraphStyle::Heading1:
                pTag = "h1";
                break;
            case ParagraphStyle::Heading2:
                pTag = "h2";
                break;
            case ParagraphStyle::Heading3:
                pTag = "h3";
                break;
            case ParagraphStyle::Quote:
                pTag = "blockquote";
                break;
            case ParagraphStyle::Code:
                pTag = "pre";
                break;
            case ParagraphStyle::Normal:
                break;
        }
        aHtml.append(u"<"_ustr + OUString::createFromAscii(pTag));
        const OUString aCss = ParagraphCss(rPara, false);
        if (!aCss.isEmpty())
            aHtml.append(u" style=\""_ustr + EscapeHtmlAttr(aCss) + u"\"");
        aHtml.append(">");
        AppendInlineHtml(aHtml, rPara, rResolver);
        aHtml.append(u"</"_ustr + OUString::createFromAscii(pTag) + u">"_ustr);
    }
    closeAllLists();
    return aHtml.makeStringAndClear();
}

std::vector<com::sun::star::guide::GuideBlock>
    ToBlocks(const std::vector<ParsedPara>& rParas)
{
    std::vector<com::sun::star::guide::GuideBlock> aResult;
    aResult.reserve(rParas.size());
    for (const ParsedPara& rPara : rParas)
    {
        com::sun::star::guide::GuideBlock aBlock;
        if (rPara.bHorizontalRule)
            aBlock.Style = com::sun::star::guide::ParagraphStyle_HORIZONTAL_RULE;
        else
        {
            switch (rPara.eStyle)
            {
                case ParagraphStyle::Normal:
                    aBlock.Style = com::sun::star::guide::ParagraphStyle_NORMAL;
                    break;
                case ParagraphStyle::Heading1:
                    aBlock.Style = com::sun::star::guide::ParagraphStyle_HEADING1;
                    break;
                case ParagraphStyle::Heading2:
                    aBlock.Style = com::sun::star::guide::ParagraphStyle_HEADING2;
                    break;
                case ParagraphStyle::Heading3:
                    aBlock.Style = com::sun::star::guide::ParagraphStyle_HEADING3;
                    break;
                case ParagraphStyle::Quote:
                    aBlock.Style = com::sun::star::guide::ParagraphStyle_QUOTE;
                    break;
                case ParagraphStyle::Code:
                    aBlock.Style = com::sun::star::guide::ParagraphStyle_CODE;
                    break;
            }
        }
        switch (rPara.eList)
        {
            case ListKind::None:
                aBlock.List = com::sun::star::guide::ListKind_NONE;
                break;
            case ListKind::Bullet:
                aBlock.List = com::sun::star::guide::ListKind_BULLET;
                break;
            case ListKind::Numbered:
                aBlock.List = com::sun::star::guide::ListKind_NUMBERED;
                break;
        }
        aBlock.ListLevel = rPara.nLevel;
        aBlock.Alignment = rPara.aFormat.nAlign;
        aBlock.IndentLeft = rPara.aFormat.nLeftIndentPt;
        aBlock.IndentRight = rPara.aFormat.nRightIndentPt;
        aBlock.IndentFirst = rPara.aFormat.nFirstLineIndentPt;
        aBlock.SpaceAbove = rPara.aFormat.nSpaceAbovePt;
        aBlock.SpaceBelow = rPara.aFormat.nSpaceBelowPt;
        aBlock.LineSpacing = rPara.aFormat.nLineSpacingPct;
        aBlock.Language = rPara.aFenceInfo;
        aBlock.Runs.realloc(rPara.aRuns.size());
        for (size_t i = 0; i < rPara.aRuns.size(); ++i)
        {
            const ParsedRun& rRun = rPara.aRuns[i];
            com::sun::star::guide::GuideRun rOut;
            switch (rRun.eKind)
            {
                case ParsedRun::Kind::Text:
                    rOut.Kind = com::sun::star::guide::RunKind_TEXT;
                    rOut.Text = rRun.aText;
                    break;
                case ParsedRun::Kind::Link:
                    rOut.Kind = com::sun::star::guide::RunKind_LINK;
                    rOut.Text = rRun.aCaption;
                    break;
                case ParsedRun::Kind::Image:
                    rOut.Kind = com::sun::star::guide::RunKind_IMAGE;
                    rOut.Text = rRun.aCaption;
                    break;
                case ParsedRun::Kind::Anchor:
                    rOut.Kind = com::sun::star::guide::RunKind_ANCHOR;
                    break;
            }
            rOut.Target = rRun.aTarget;
            rOut.Width = rRun.nWidthPx;
            rOut.Bold = rRun.aState.bBold;
            rOut.Italic = rRun.aState.bItalic;
            rOut.Underline = rRun.aState.bUnderline;
            rOut.Strikeout = rRun.aState.bStrike;
            rOut.Escapement = rRun.aState.nEscapement;
            rOut.FontFamily = rRun.aState.sFontFamily;
            rOut.FontSize = rRun.aState.nFontSizePt;
            rOut.TextColor = static_cast<sal_Int32>(rRun.aState.aTextColor);
            rOut.BackgroundColor = static_cast<sal_Int32>(rRun.aState.aBackgroundColor);
            aBlock.Runs.getArray()[i] = std::move(rOut);
        }
        aResult.push_back(std::move(aBlock));
    }
    return aResult;
}

std::vector<ParsedPara>
    FromBlocks(const std::vector<com::sun::star::guide::GuideBlock>& rBlocks)
{
    std::vector<ParsedPara> aResult;
    aResult.reserve(rBlocks.size());
    for (const com::sun::star::guide::GuideBlock& rBlock : rBlocks)
    {
        ParsedPara aPara;
        if (rBlock.Style == com::sun::star::guide::ParagraphStyle_HORIZONTAL_RULE)
        {
            aPara.bHorizontalRule = true;
            aPara.eStyle = ParagraphStyle::Normal;
        }
        else
        {
            switch (rBlock.Style)
            {
                case com::sun::star::guide::ParagraphStyle_HEADING1:
                    aPara.eStyle = ParagraphStyle::Heading1;
                    break;
                case com::sun::star::guide::ParagraphStyle_HEADING2:
                    aPara.eStyle = ParagraphStyle::Heading2;
                    break;
                case com::sun::star::guide::ParagraphStyle_HEADING3:
                    aPara.eStyle = ParagraphStyle::Heading3;
                    break;
                case com::sun::star::guide::ParagraphStyle_QUOTE:
                    aPara.eStyle = ParagraphStyle::Quote;
                    break;
                case com::sun::star::guide::ParagraphStyle_CODE:
                    aPara.eStyle = ParagraphStyle::Code;
                    break;
                default:
                    aPara.eStyle = ParagraphStyle::Normal;
                    break;
            }
        }
        switch (rBlock.List)
        {
            case com::sun::star::guide::ListKind_BULLET:
                aPara.eList = ListKind::Bullet;
                break;
            case com::sun::star::guide::ListKind_NUMBERED:
                aPara.eList = ListKind::Numbered;
                break;
            default:
                aPara.eList = ListKind::None;
                break;
        }
        aPara.nLevel = static_cast<sal_Int16>(std::clamp<sal_Int32>(rBlock.ListLevel, 0, 8));
        aPara.aFormat.nAlign = std::clamp<sal_Int32>(rBlock.Alignment, 0, 3);
        aPara.aFormat.nLeftIndentPt = rBlock.IndentLeft;
        aPara.aFormat.nRightIndentPt = rBlock.IndentRight;
        aPara.aFormat.nFirstLineIndentPt = rBlock.IndentFirst;
        aPara.aFormat.nSpaceAbovePt = rBlock.SpaceAbove;
        aPara.aFormat.nSpaceBelowPt = rBlock.SpaceBelow;
        aPara.aFormat.nLineSpacingPct = rBlock.LineSpacing > 0 ? rBlock.LineSpacing : 100;
        aPara.aFenceInfo = rBlock.Language;
        aPara.bFromFence = !rBlock.Language.isEmpty();
        aPara.aRuns.reserve(rBlock.Runs.getLength());
        for (const com::sun::star::guide::GuideRun& rRun : rBlock.Runs)
        {
            ParsedRun aParsed;
            switch (rRun.Kind)
            {
                case com::sun::star::guide::RunKind_LINK:
                    aParsed.eKind = ParsedRun::Kind::Link;
                    aParsed.aCaption = rRun.Text;
                    aParsed.aTarget = rRun.Target;
                    break;
                case com::sun::star::guide::RunKind_IMAGE:
                    aParsed.eKind = ParsedRun::Kind::Image;
                    aParsed.aCaption = rRun.Text;
                    aParsed.aTarget = rRun.Target;
                    aParsed.nWidthPx = std::max<sal_Int32>(0, rRun.Width);
                    break;
                case com::sun::star::guide::RunKind_ANCHOR:
                    aParsed.eKind = ParsedRun::Kind::Anchor;
                    aParsed.aTarget = rRun.Target;
                    break;
                default:
                    aParsed.eKind = ParsedRun::Kind::Text;
                    aParsed.aText = rRun.Text;
                    break;
            }
            aParsed.aState.bBold = rRun.Bold;
            aParsed.aState.bItalic = rRun.Italic;
            aParsed.aState.bUnderline = rRun.Underline;
            aParsed.aState.bStrike = rRun.Strikeout;
            aParsed.aState.nEscapement = static_cast<int>(rRun.Escapement);
            aParsed.aState.sFontFamily = rRun.FontFamily;
            aParsed.aState.nFontSizePt = rRun.FontSize > 0 ? rRun.FontSize : 12;
            auto toColor = [](sal_Int32 nValue) -> Color
            {
                if (nValue == static_cast<sal_Int32>(0xFFFFFFFF))
                    return COL_AUTO;
                return Color(static_cast<sal_uInt32>(nValue) & 0xFFFFFFu);
            };
            aParsed.aState.aTextColor = toColor(rRun.TextColor);
            aParsed.aState.aBackgroundColor = toColor(rRun.BackgroundColor);
            aPara.aRuns.push_back(std::move(aParsed));
        }
        aResult.push_back(std::move(aPara));
    }
    return aResult;
}

} // namespace guide::content

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
