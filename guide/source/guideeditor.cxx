/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideeditor.hxx"
#include "guidefields.hxx"

#include <com/sun/star/util/SearchAlgorithms2.hpp>
#include <editeng/EPaM.hxx>
#include <editeng/adjustitem.hxx>
#include <editeng/colritem.hxx>
#include <editeng/crossedoutitem.hxx>
#include <editeng/eeitem.hxx>
#include <editeng/escapementitem.hxx>
#include <editeng/fhgtitem.hxx>
#include <editeng/flditem.hxx>
#include <editeng/fontitem.hxx>
#include <editeng/lrspitem.hxx>
#include <editeng/lspcitem.hxx>
#include <editeng/numitem.hxx>
#include <editeng/postitem.hxx>
#include <editeng/udlnitem.hxx>
#include <editeng/ulspitem.hxx>
#include <editeng/wghtitem.hxx>
#include <i18nutil/searchopt.hxx>
#include <i18nutil/transliteration.hxx>
#include <svl/itemset.hxx>
#include <svl/intitem.hxx>
#include <unotools/textsearch.hxx>
#include <rtl/ref.hxx>
#include <rtl/ustrbuf.hxx>
#include <tools/stream.hxx>
#include <vcl/commandevent.hxx>
#include <vcl/event.hxx>
#include <vcl/ptrstyle.hxx>
#include <vcl/keycod.hxx>
#include <vcl/keycodes.hxx>
#include <vcl/settings.hxx>
#include <vcl/graph.hxx>
#include <vcl/graphicfilter.hxx>
#include <vcl/svapp.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/DrawingArea.hxx>

#include <unicode/uchar.h>

#include <algorithm>
#include <vector>

namespace guide
{
OUString HorizontalRuleText()
{
    OUStringBuffer aBuf;
    for (int i = 0; i < 40; ++i)
        aBuf.append(sal_Unicode(0x2500));
    return aBuf.makeStringAndClear();
}

bool IsHorizontalRuleText(const OUString& rText)
{
    if (rText.getLength() < 4)
        return false;
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
        if (rText[i] != 0x2500)
            return false;
    return true;
}

namespace
{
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

bool IsMonospaceFamily(const OUString& rFamily)
{
    const OUString aLower = rFamily.toAsciiLowerCase();
    return aLower.indexOf(u"mono") >= 0 || aLower.indexOf(u"courier") >= 0
           || aLower.indexOf(u"consol") >= 0 || aLower.indexOf(u"menlo") >= 0;
}

SvxFontItem DefaultFontItem(EditEngine& rEngine, sal_uInt16 nWhich)
{
    SfxItemPool* pPool = rEngine.GetItemPool();
    return SvxFontItem(static_cast<const SvxFontItem&>(pPool->GetUserOrPoolDefaultItem(nWhich)));
}

sal_UCS4 BulletCodePoint(sal_Int16 nLevel)
{
    switch (nLevel % 3)
    {
        case 1:
            return 0x25E6;
        case 2:
            return 0x25AA;
        default:
            return 0x2022;
    }
}

SvxNumRule MakeListRule(ListKind eKind)
{
    SvxNumRule aRule(SvxNumRuleFlags::BULLET_REL_SIZE | SvxNumRuleFlags::BULLET_COLOR
                         | SvxNumRuleFlags::CONTINUOUS,
                     10, false, SvxNumRuleType::NUMBERING,
                     SvxNumberFormat::LABEL_WIDTH_AND_POSITION);
    for (sal_uInt16 i = 0; i < 10; ++i)
    {
        if (eKind == ListKind::Bullet)
        {
            SvxNumberFormat aFmt(SVX_NUM_CHAR_SPECIAL);
            aFmt.SetBulletChar(BulletCodePoint(static_cast<sal_Int16>(i)));
            aFmt.SetBulletRelSize(100);
            aFmt.SetBulletColor(COL_AUTO);
            aFmt.SetStart(1);
            aFmt.SetNumAdjust(SvxAdjust::Left);
            aFmt.SetListFormat(u""_ustr, u""_ustr, i);
            aFmt.SetAbsLSpace(ListIndentTwip(static_cast<sal_Int16>(i)));
            aFmt.SetFirstLineOffset(-360);
            aRule.SetLevel(i, aFmt);
        }
        else
        {
            SvxNumberFormat aFmt(SVX_NUM_ARABIC);
            aFmt.SetListFormat(u""_ustr, u"."_ustr, i);
            aFmt.SetStart(1);
            aFmt.SetNumAdjust(SvxAdjust::Left);
            aFmt.SetBulletRelSize(100);
            aFmt.SetAbsLSpace(ListIndentTwip(static_cast<sal_Int16>(i)));
            aFmt.SetFirstLineOffset(-360);
            aRule.SetLevel(i, aFmt);
        }
    }
    return aRule;
}

bool IsWordChar(sal_Unicode c)
{
    return c == u'_' || u_isalnum(static_cast<UChar32>(c));
}

template <typename F>
void ForEachMatch(const OUString& rText, const OUString& rNeedle, const FindOptions& rOptions,
                  F&& rFunc)
{
    if (rText.isEmpty() || rNeedle.isEmpty())
        return;
    i18nutil::SearchOptions2 aOptions;
    aOptions.AlgorithmType2 = css::util::SearchAlgorithms2::ABSOLUTE;
    aOptions.transliterateFlags
        = rOptions.bMatchCase ? TransliterationFlags::NONE : TransliterationFlags::IGNORE_CASE;
    aOptions.searchString = rNeedle;
    utl::TextSearch aSearch(aOptions);
    const sal_Int32 nLen = rText.getLength();
    sal_Int32 nPos = 0;
    while (nPos <= nLen)
    {
        sal_Int32 nStart = nPos;
        sal_Int32 nEnd = nLen;
        if (!aSearch.SearchForward(rText, &nStart, &nEnd))
            break;
        if (nEnd <= nStart)
            break;
        bool bAccept = true;
        if (rOptions.bWholeWords)
        {
            if (nStart > 0 && IsWordChar(rText[nStart - 1]))
                bAccept = false;
            if (nEnd < nLen && IsWordChar(rText[nEnd]))
                bAccept = false;
        }
        if (bAccept && rFunc(nStart, nEnd))
            return;
        nPos = bAccept ? nEnd : nStart + 1;
    }
}

int AlignmentFromAdjust(SvxAdjust eAdjust)
{
    switch (eAdjust)
    {
        case SvxAdjust::Center:
            return 1;
        case SvxAdjust::Right:
            return 2;
        case SvxAdjust::Block:
            return 3;
        default:
            return 0;
    }
}

SvxAdjust AdjustFromAlignment(int nAlign)
{
    switch (nAlign)
    {
        case 1:
            return SvxAdjust::Center;
        case 2:
            return SvxAdjust::Right;
        case 3:
            return SvxAdjust::Block;
        default:
            return SvxAdjust::Left;
    }
}

ParagraphStyle ClassifyParagraph(const EditEngine& rEngine, sal_Int32 nPara)
{
    const sal_Int32 nLen = rEngine.GetTextLen(nPara);
    const SfxItemSet aSet = rEngine.GetAttribs(nPara, 0, nLen > 0 ? 1 : 0);
    sal_Int32 nHeight = 240;
    if (const SvxFontHeightItem* pHeight
        = static_cast<const SvxFontHeightItem*>(aSet.GetItem(EE_CHAR_FONTHEIGHT, false)))
        nHeight = pHeight->GetHeight();
    FontWeight eWeight = WEIGHT_NORMAL;
    if (const SvxWeightItem* pWeight
        = static_cast<const SvxWeightItem*>(aSet.GetItem(EE_CHAR_WEIGHT, false)))
        eWeight = pWeight->GetWeight();
    FontItalic eItalic = ITALIC_NONE;
    if (const SvxPostureItem* pPosture
        = static_cast<const SvxPostureItem*>(aSet.GetItem(EE_CHAR_ITALIC, false)))
        eItalic = pPosture->GetPosture();
    OUString aFamily;
    if (const SvxFontItem* pFont
        = static_cast<const SvxFontItem*>(aSet.GetItem(EE_CHAR_FONTINFO, false)))
        aFamily = pFont->GetFamilyName();

    const sal_Int32 nSpaceAbove = rEngine.GetParaAttrib(nPara, EE_PARA_ULSPACE).GetUpper();
    if (eWeight >= WEIGHT_BOLD)
    {
        if (nHeight >= 420 && nSpaceAbove >= 200)
            return ParagraphStyle::Heading1;
        if (nHeight >= 320 && nSpaceAbove >= 160)
            return ParagraphStyle::Heading2;
        if (nHeight >= 260 && nSpaceAbove >= 120)
            return ParagraphStyle::Heading3;
    }
    if (IsMonospaceFamily(aFamily))
        return ParagraphStyle::Code;
    if (eItalic != ITALIC_NONE)
    {
        const SvxLRSpaceItem& rLR = rEngine.GetParaAttrib(nPara, EE_PARA_LRSPACE);
        if (rLR.ResolveTextLeft({}) > 0)
            return ParagraphStyle::Quote;
    }
    return ParagraphStyle::Normal;
}

OUString EscapeHtmlText(const OUString& rText)
{
    OUStringBuffer aOut;
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        switch (rText[i])
        {
            case u'&': aOut.append("&amp;"); break;
            case u'<': aOut.append("&lt;"); break;
            case u'>': aOut.append("&gt;"); break;
            case u'"': aOut.append("&quot;"); break;
            default: aOut.append(rText[i]); break;
        }
    }
    return aOut.makeStringAndClear();
}

OUString EscapeHtmlAttr(const OUString& rText)
{
    OUStringBuffer aOut;
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        const sal_Unicode c = rText[i];
        switch (c)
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
                aOut.append(c);
                break;
        }
    }
    return aOut.makeStringAndClear();
}

void AppendHtmlText(OUStringBuffer& rOut, const OUString& rText)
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

OUString ColorToCss(const Color& rColor)
{
    static const char aDigits[] = "0123456789abcdef";
    OUStringBuffer aOut(u"#");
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

void AppendInlineHtml(OUStringBuffer& rOut, EditEngine& rEngine, sal_Int32 nPara,
                      const OUString& rText,
                      const std::function<OUString(const OUString&)>& rResolver)
{
    const sal_Int32 nLen = rText.getLength();
    std::vector<EECharAttrib> aAttrs;
    rEngine.GetCharAttribs(nPara, aAttrs);
    struct FieldInfo
    {
        OUString aUrl;
        OUString aRepresentation;
    };
    std::map<sal_Int32, FieldInfo> aFields;
    std::vector<sal_Int32> aBreaks{ 0, nLen };
    for (const EECharAttrib& rAttr : aAttrs)
    {
        aBreaks.push_back(std::clamp<sal_Int32>(rAttr.nStart, 0, nLen));
        aBreaks.push_back(std::clamp<sal_Int32>(rAttr.nEnd, 0, nLen));
        if (rAttr.pAttr && rAttr.pAttr->Which() == EE_FEATURE_FIELD
            && rAttr.nEnd == rAttr.nStart + 1)
        {
            const auto* pItem = static_cast<const SvxFieldItem*>(rAttr.pAttr);
            if (const auto* pUrl = dynamic_cast<const SvxURLField*>(pItem->GetField()))
                aFields[rAttr.nStart] = { pUrl->GetURL(), pUrl->GetRepresentation() };
        }
    }
    std::sort(aBreaks.begin(), aBreaks.end());
    aBreaks.erase(std::unique(aBreaks.begin(), aBreaks.end()), aBreaks.end());
    const OUString aDefaultFamily
        = static_cast<const SvxFontItem&>(
              rEngine.GetItemPool()->GetUserOrPoolDefaultItem(EE_CHAR_FONTINFO))
              .GetFamilyName();
    for (size_t i = 0; i + 1 < aBreaks.size(); ++i)
    {
        const sal_Int32 nStart = aBreaks[i];
        const sal_Int32 nEnd = aBreaks[i + 1];
        if (nEnd <= nStart)
            continue;
        const SfxItemSet aSet = rEngine.GetAttribs(nPara, nStart, nEnd);
        auto itField = aFields.find(nStart);
        const bool bField = itField != aFields.end() && nEnd == nStart + 1;
        if (bField)
        {
            if (IsAnchorUrl(itField->second.aUrl))
            {
                OUString aName;
                if (DecodeAnchorUrl(itField->second.aUrl, aName))
                    rOut.append(u"<a id=\"" + EscapeHtmlAttr(aName) + u"\"></a>");
                continue;
            }
            if (IsImageUrl(itField->second.aUrl))
            {
                ImageRef aImage;
                if (DecodeImageUrl(itField->second.aUrl, aImage))
                {
                    rOut.append(u"<img src=\"" + EscapeHtmlAttr(aImage.aPath) + u"\" alt=\""
                                + EscapeHtmlAttr(aImage.aCaption) + u"\"");
                    if (aImage.nWidthPx > 0)
                        rOut.append(u" width=\"" + OUString::number(aImage.nWidthPx) + u"\"");
                    rOut.append(u">");
                }
                continue;
            }
        }
        bool bBold = false;
        if (const SvxWeightItem* pWeight
            = static_cast<const SvxWeightItem*>(aSet.GetItem(EE_CHAR_WEIGHT, false)))
            bBold = pWeight->GetWeight() >= WEIGHT_BOLD;
        bool bItalic = false;
        if (const SvxPostureItem* pPosture
            = static_cast<const SvxPostureItem*>(aSet.GetItem(EE_CHAR_ITALIC, false)))
            bItalic = pPosture->GetPosture() != ITALIC_NONE;
        bool bUnderline = false;
        if (const SvxUnderlineItem* pUnderline
            = static_cast<const SvxUnderlineItem*>(aSet.GetItem(EE_CHAR_UNDERLINE, false)))
            bUnderline = pUnderline->GetLineStyle() != LINESTYLE_NONE;
        bool bStrike = false;
        if (const SvxCrossedOutItem* pStrike
            = static_cast<const SvxCrossedOutItem*>(aSet.GetItem(EE_CHAR_STRIKEOUT, false)))
            bStrike = pStrike->GetStrikeout() != STRIKEOUT_NONE;
        SvxEscapement eEsc = SvxEscapement::Off;
        if (const SvxEscapementItem* pEsc
            = static_cast<const SvxEscapementItem*>(aSet.GetItem(EE_CHAR_ESCAPEMENT, false)))
            eEsc = pEsc->GetEscapement();

        OUString aStyle;
        if (const SvxColorItem* pColor
            = static_cast<const SvxColorItem*>(aSet.GetItem(EE_CHAR_COLOR, false)))
        {
            if (pColor->GetValue() != COL_AUTO)
                aStyle += u"color:"_ustr + ColorToCss(pColor->GetValue()) + u";"_ustr;
        }
        if (const SvxColorItem* pBg
            = static_cast<const SvxColorItem*>(aSet.GetItem(EE_CHAR_BKGCOLOR, false)))
        {
            if (pBg->GetValue() != COL_AUTO)
                aStyle += u"background-color:"_ustr + ColorToCss(pBg->GetValue()) + u";"_ustr;
        }
        if (const SvxFontItem* pFont
            = static_cast<const SvxFontItem*>(aSet.GetItem(EE_CHAR_FONTINFO, false)))
        {
            const OUString& rFamily = pFont->GetFamilyName();
            if (!rFamily.isEmpty() && rFamily != aDefaultFamily)
                aStyle += u"font-family:'"_ustr + EscapeHtmlAttr(rFamily) + u"';"_ustr;
        }
        if (const SvxFontHeightItem* pHeight
            = static_cast<const SvxFontHeightItem*>(aSet.GetItem(EE_CHAR_FONTHEIGHT, false)))
        {
            const sal_Int32 nPt = TwipToPt(pHeight->GetHeight());
            if (nPt > 0 && nPt != 12)
                aStyle += u"font-size:"_ustr + OUString::number(nPt) + u"pt;"_ustr;
        }
        if (!aStyle.isEmpty())
            rOut.append(u"<span style=\"" + EscapeHtmlAttr(aStyle) + u"\">"_ustr);
        if (bBold)
            rOut.append("<strong>");
        if (bItalic)
            rOut.append("<em>");
        if (bUnderline)
            rOut.append("<u>");
        if (bStrike)
            rOut.append("<s>");
        if (eEsc == SvxEscapement::Superscript)
            rOut.append("<sup>");
        else if (eEsc == SvxEscapement::Subscript)
            rOut.append("<sub>");

        if (bField)
        {
            const FieldInfo& rInfo = itField->second;
            OUString aHref = rResolver ? rResolver(rInfo.aUrl) : rInfo.aUrl;
            const OUString& rLabel
                = rInfo.aRepresentation.isEmpty() ? rInfo.aUrl : rInfo.aRepresentation;
            rOut.append(u"<a href=\""_ustr + EscapeHtmlAttr(aHref) + u"\">"_ustr);
            AppendHtmlText(rOut, rLabel);
            rOut.append("</a>");
        }
        else if (nLen == 0)
            rOut.append("<br>");
        else
            AppendHtmlText(rOut, rText.copy(nStart, nEnd - nStart));

        if (eEsc == SvxEscapement::Subscript)
            rOut.append("</sub>");
        else if (eEsc == SvxEscapement::Superscript)
            rOut.append("</sup>");
        if (bStrike)
            rOut.append("</s>");
        if (bUnderline)
            rOut.append("</u>");
        if (bItalic)
            rOut.append("</em>");
        if (bBold)
            rOut.append("</strong>");
        if (!aStyle.isEmpty())
            rOut.append("</span>");
    }
    if (nLen == 0 && aBreaks.size() <= 2)
        rOut.append("<br>");
}

OUString ParagraphCss(EditEngine& rEngine, sal_Int32 nPara, bool bList)
{
    OUStringBuffer aStyle;
    const SvxAdjustItem& rAdj = rEngine.GetParaAttrib(nPara, EE_PARA_JUST);
    switch (rAdj.GetAdjust())
    {
        case SvxAdjust::Center:
            aStyle.append("text-align:center;");
            break;
        case SvxAdjust::Right:
            aStyle.append("text-align:right;");
            break;
        case SvxAdjust::Block:
            aStyle.append("text-align:justify;");
            break;
        default:
            break;
    }
    if (!bList)
    {
        const SvxLRSpaceItem& rLR = rEngine.GetParaAttrib(nPara, EE_PARA_LRSPACE);
        const sal_Int32 nLeft = TwipToPt(rLR.ResolveTextLeft({}));
        const sal_Int32 nRight = TwipToPt(rLR.ResolveRight({}));
        const sal_Int32 nFirst = TwipToPt(rLR.ResolveTextFirstLineOffset({}));
        if (nLeft)
            aStyle.append(u"margin-left:" + OUString::number(nLeft) + u"pt;");
        if (nRight)
            aStyle.append(u"margin-right:" + OUString::number(nRight) + u"pt;");
        if (nFirst)
            aStyle.append(u"text-indent:" + OUString::number(nFirst) + u"pt;");
    }
    const SvxULSpaceItem& rUL = rEngine.GetParaAttrib(nPara, EE_PARA_ULSPACE);
    aStyle.append(u"margin-top:" + OUString::number(TwipToPt(rUL.GetUpper())) + u"pt;");
    aStyle.append(u"margin-bottom:" + OUString::number(TwipToPt(rUL.GetLower())) + u"pt;");
    return aStyle.makeStringAndClear();
}
class GuideEditEngine final : public EditEngine
{
public:
    explicit GuideEditEngine(SfxItemPool* pItemPool)
        : EditEngine(pItemPool)
    {
    }

    OUString CalcFieldValue(const SvxFieldItem& rField, sal_Int32 nPara, sal_Int32 nPos,
                            std::optional<Color>& rpTxtColor,
                            std::optional<Color>& rpFldColor,
                            std::optional<FontLineStyle>& rpFldLineStyle) override
    {
        if (const SvxFieldData* pData = rField.GetField())
        {
            if (const auto* pUrl = dynamic_cast<const SvxURLField*>(pData))
            {
                if (IsAnchorUrl(pUrl->GetURL()) || IsImageUrl(pUrl->GetURL()))
                {
                    rpTxtColor.reset();
                    rpFldColor.reset();
                    rpFldLineStyle.reset();
                    if (IsImageUrl(pUrl->GetURL()))
                        return u"\u200B"_ustr;
                    return OUString();
                }
                rpTxtColor = Color(0x0000AA);
                rpFldColor.reset();
                rpFldLineStyle = LINESTYLE_SINGLE;
                return pUrl->GetRepresentation().isEmpty() ? pUrl->GetURL()
                                                           : pUrl->GetRepresentation();
            }
        }
        return EditEngine::CalcFieldValue(rField, nPara, nPos, rpTxtColor, rpFldColor,
                                          rpFldLineStyle);
    }
};
}

OUString RawParagraphText(const EditEngine& rEngine, sal_Int32 nPara)
{
    const OUString aExpanded = rEngine.GetText(nPara);
    const sal_Int32 nRawLen = rEngine.GetTextLen(nPara);
    std::vector<EECharAttrib> aAttrs;
    rEngine.GetCharAttribs(nPara, aAttrs);
    struct FieldSpan
    {
        sal_Int32 nPos;
        sal_Int32 nDisplayLen;
    };
    std::vector<FieldSpan> aFields;
    for (const EECharAttrib& rAttr : aAttrs)
    {
        if (!rAttr.pAttr || rAttr.pAttr->Which() != EE_FEATURE_FIELD
            || rAttr.nEnd != rAttr.nStart + 1)
            continue;
        const auto* pItem = static_cast<const SvxFieldItem*>(rAttr.pAttr);
        const auto* pUrl = dynamic_cast<const SvxURLField*>(pItem->GetField());
        if (!pUrl)
            continue;
        sal_Int32 nDisplayLen = 1;
        if (IsAnchorUrl(pUrl->GetURL()))
            nDisplayLen = 0;
        else if (IsImageUrl(pUrl->GetURL()))
            nDisplayLen = 1;
        else
        {
            const OUString& rRepr = pUrl->GetRepresentation();
            nDisplayLen = rRepr.isEmpty() ? pUrl->GetURL().getLength() : rRepr.getLength();
        }
        aFields.push_back({ rAttr.nStart, nDisplayLen });
    }
    std::sort(aFields.begin(), aFields.end(),
              [](const FieldSpan& rA, const FieldSpan& rB) { return rA.nPos < rB.nPos; });
    OUStringBuffer aOut;
    sal_Int32 nRaw = 0;
    sal_Int32 nExpanded = 0;
    const sal_Int32 nExpandedLen = aExpanded.getLength();
    for (const FieldSpan& rField : aFields)
    {
        if (rField.nPos < nRaw || rField.nPos >= nRawLen)
            continue;
        const sal_Int32 nPlain = rField.nPos - nRaw;
        if (nPlain > 0 && nExpanded < nExpandedLen)
        {
            const sal_Int32 nTake = std::min(nPlain, nExpandedLen - nExpanded);
            aOut.append(aExpanded.subView(nExpanded, nTake));
            nExpanded += nTake;
        }
        aOut.append(u'\x0001');
        nExpanded += rField.nDisplayLen;
        nRaw = rField.nPos + 1;
    }
    if (nRaw < nRawLen && nExpanded < nExpandedLen)
        aOut.append(aExpanded.subView(nExpanded,
                                      std::min(nRawLen - nRaw, nExpandedLen - nExpanded)));
    return aOut.makeStringAndClear();
}

GuideEditView::GuideEditView() { SetAcceptsTab(true); }

GuideEditView::~GuideEditView() = default;

void GuideEditView::makeEditEngine()
{
    rtl::Reference<SfxItemPool> pItemPool = EditEngine::CreatePool();
    vcl::Font aAppFont(Application::GetSettings().GetStyleSettings().GetAppFont());
    for (sal_uInt16 nWhich : { sal_uInt16(EE_CHAR_FONTINFO), sal_uInt16(EE_CHAR_FONTINFO_CJK),
                               sal_uInt16(EE_CHAR_FONTINFO_CTL) })
        pItemPool->SetUserDefaultItem(SvxFontItem(aAppFont.GetFamilyTypeMaybeAskConfig(),
                                                  aAppFont.GetFamilyName(), u""_ustr,
                                                  PITCH_DONTKNOW, RTL_TEXTENCODING_DONTKNOW,
                                                  nWhich));
    for (sal_uInt16 nWhich : { sal_uInt16(EE_CHAR_FONTHEIGHT),
                               sal_uInt16(EE_CHAR_FONTHEIGHT_CJK),
                               sal_uInt16(EE_CHAR_FONTHEIGHT_CTL) })
        pItemPool->SetUserDefaultItem(SvxFontHeightItem(240, 100, nWhich));
    pItemPool->SetUserDefaultItem(SvxULSpaceItem(0, 120, EE_PARA_ULSPACE));
    m_xEditEngine.reset(new GuideEditEngine(pItemPool.get()));
}

void GuideEditView::NotifyChanged()
{
    if (m_aChangeHdl)
        m_aChangeHdl();
}

ParagraphStyle GuideEditView::StyleOfParagraph(sal_Int32 nPara) const
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine || nPara < 0 || nPara >= pEngine->GetParagraphCount())
        return ParagraphStyle::Normal;
    return ClassifyParagraph(*pEngine, nPara);
}

SfxItemSet GuideEditView::CurrentAttribs() const
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    return pEngine->GetAttribs(pView->GetSelection());
}

void GuideEditView::ApplyCharItem(const SfxPoolItem& rItem)
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView)
        return;
    SfxItemSet aSet(pEngine->GetEmptyItemSet());
    aSet.Put(rItem);
    pEngine->QuickSetAttribs(aSet, pView->GetSelection());
    Invalidate();
    NotifyChanged();
}

void GuideEditView::ApplyCharItems(const SfxItemSet& rSet)
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView)
        return;
    pEngine->QuickSetAttribs(rSet, pView->GetSelection());
    Invalidate();
    NotifyChanged();
}

void GuideEditView::ToggleBold()
{
    if (!GetEditEngine() || !GetEditView())
        return;
    const SfxItemSet aCur = CurrentAttribs();
    const SvxWeightItem* pItem
        = static_cast<const SvxWeightItem*>(aCur.GetItem(EE_CHAR_WEIGHT, false));
    const bool bBold = pItem && pItem->GetWeight() >= WEIGHT_BOLD;
    ApplyCharItem(SvxWeightItem(bBold ? WEIGHT_NORMAL : WEIGHT_BOLD, EE_CHAR_WEIGHT));
}

void GuideEditView::ToggleItalic()
{
    if (!GetEditEngine() || !GetEditView())
        return;
    const SfxItemSet aCur = CurrentAttribs();
    const SvxPostureItem* pItem
        = static_cast<const SvxPostureItem*>(aCur.GetItem(EE_CHAR_ITALIC, false));
    const bool bItalic = pItem && pItem->GetPosture() != ITALIC_NONE;
    ApplyCharItem(SvxPostureItem(bItalic ? ITALIC_NONE : ITALIC_NORMAL, EE_CHAR_ITALIC));
}

void GuideEditView::ToggleUnderline()
{
    if (!GetEditEngine() || !GetEditView())
        return;
    const SfxItemSet aCur = CurrentAttribs();
    const SvxUnderlineItem* pItem
        = static_cast<const SvxUnderlineItem*>(aCur.GetItem(EE_CHAR_UNDERLINE, false));
    const bool bUnderline = pItem && pItem->GetLineStyle() != LINESTYLE_NONE;
    ApplyCharItem(SvxUnderlineItem(bUnderline ? LINESTYLE_NONE : LINESTYLE_SINGLE,
                                   EE_CHAR_UNDERLINE));
}

void GuideEditView::ToggleStrikeout()
{
    if (!GetEditEngine() || !GetEditView())
        return;
    const SfxItemSet aCur = CurrentAttribs();
    const SvxCrossedOutItem* pItem
        = static_cast<const SvxCrossedOutItem*>(aCur.GetItem(EE_CHAR_STRIKEOUT, false));
    const bool bStrike = pItem && pItem->GetStrikeout() != STRIKEOUT_NONE;
    ApplyCharItem(SvxCrossedOutItem(bStrike ? STRIKEOUT_NONE : STRIKEOUT_SINGLE,
                                    EE_CHAR_STRIKEOUT));
}

void GuideEditView::ToggleSuperscript()
{
    if (!GetEditEngine() || !GetEditView())
        return;
    const SfxItemSet aCur = CurrentAttribs();
    const SvxEscapementItem* pItem
        = static_cast<const SvxEscapementItem*>(aCur.GetItem(EE_CHAR_ESCAPEMENT, false));
    const bool bSuper = pItem && pItem->GetEscapement() == SvxEscapement::Superscript;
    ApplyCharItem(SvxEscapementItem(bSuper ? SvxEscapement::Off : SvxEscapement::Superscript,
                                    EE_CHAR_ESCAPEMENT));
}

void GuideEditView::ToggleSubscript()
{
    if (!GetEditEngine() || !GetEditView())
        return;
    const SfxItemSet aCur = CurrentAttribs();
    const SvxEscapementItem* pItem
        = static_cast<const SvxEscapementItem*>(aCur.GetItem(EE_CHAR_ESCAPEMENT, false));
    const bool bSub = pItem && pItem->GetEscapement() == SvxEscapement::Subscript;
    ApplyCharItem(SvxEscapementItem(bSub ? SvxEscapement::Off : SvxEscapement::Subscript,
                                    EE_CHAR_ESCAPEMENT));
}

bool GuideEditView::IsBold() const
{
    if (!GetEditEngine() || !GetEditView())
        return false;
    const SfxItemSet aCur = CurrentAttribs();
    const SvxWeightItem* pItem
        = static_cast<const SvxWeightItem*>(aCur.GetItem(EE_CHAR_WEIGHT, false));
    return pItem && pItem->GetWeight() >= WEIGHT_BOLD;
}

bool GuideEditView::IsItalic() const
{
    if (!GetEditEngine() || !GetEditView())
        return false;
    const SfxItemSet aCur = CurrentAttribs();
    const SvxPostureItem* pItem
        = static_cast<const SvxPostureItem*>(aCur.GetItem(EE_CHAR_ITALIC, false));
    return pItem && pItem->GetPosture() != ITALIC_NONE;
}

bool GuideEditView::IsUnderline() const
{
    if (!GetEditEngine() || !GetEditView())
        return false;
    const SfxItemSet aCur = CurrentAttribs();
    const SvxUnderlineItem* pItem
        = static_cast<const SvxUnderlineItem*>(aCur.GetItem(EE_CHAR_UNDERLINE, false));
    return pItem && pItem->GetLineStyle() != LINESTYLE_NONE;
}

bool GuideEditView::IsStrikeout() const
{
    if (!GetEditEngine() || !GetEditView())
        return false;
    const SfxItemSet aCur = CurrentAttribs();
    const SvxCrossedOutItem* pItem
        = static_cast<const SvxCrossedOutItem*>(aCur.GetItem(EE_CHAR_STRIKEOUT, false));
    return pItem && pItem->GetStrikeout() != STRIKEOUT_NONE;
}

bool GuideEditView::IsSuperscript() const
{
    if (!GetEditEngine() || !GetEditView())
        return false;
    const SfxItemSet aCur = CurrentAttribs();
    const SvxEscapementItem* pItem
        = static_cast<const SvxEscapementItem*>(aCur.GetItem(EE_CHAR_ESCAPEMENT, false));
    return pItem && pItem->GetEscapement() == SvxEscapement::Superscript;
}

bool GuideEditView::IsSubscript() const
{
    if (!GetEditEngine() || !GetEditView())
        return false;
    const SfxItemSet aCur = CurrentAttribs();
    const SvxEscapementItem* pItem
        = static_cast<const SvxEscapementItem*>(aCur.GetItem(EE_CHAR_ESCAPEMENT, false));
    return pItem && pItem->GetEscapement() == SvxEscapement::Subscript;
}

void GuideEditView::ApplyListParagraph(sal_Int32 nPara, ListKind eKind, sal_Int16 nLevel)
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return;
    if (nPara < 0 || nPara >= pEngine->GetParagraphCount())
        return;
    SfxItemSet aPara(pEngine->GetParaAttribs(nPara));
    if (eKind == ListKind::None)
    {
        aPara.ClearItem(EE_PARA_NUMBULLET);
        aPara.ClearItem(EE_PARA_OUTLLEVEL);
        SvxLRSpaceItem aLR = static_cast<const SvxLRSpaceItem&>(
            pEngine->GetParaAttrib(nPara, EE_PARA_LRSPACE));
        aLR.SetTextLeft(SvxIndentValue::zero());
        aLR.SetTextFirstLineOffset(SvxIndentValue::zero());
        aPara.Put(aLR);
    }
    else
    {
        nLevel = std::clamp<sal_Int16>(nLevel, 0, 8);
        SvxNumRule aRule = MakeListRule(eKind);
        aPara.Put(SvxNumBulletItem(std::move(aRule), EE_PARA_NUMBULLET));
        aPara.Put(SfxInt16Item(EE_PARA_OUTLLEVEL, nLevel));
        SvxLRSpaceItem aLR = static_cast<const SvxLRSpaceItem&>(
            pEngine->GetParaAttrib(nPara, EE_PARA_LRSPACE));
        aLR.SetTextLeft(SvxIndentValue::twips(ListIndentTwip(nLevel)));
        aLR.SetTextFirstLineOffset(SvxIndentValue::zero());
        aPara.Put(aLR);
    }
    pEngine->SetParaAttribs(nPara, aPara);
}

ListKind GuideEditView::GetListInfo(sal_Int32 nPara, sal_Int16* pLevel) const
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return ListKind::None;
    if (nPara < 0 || nPara >= pEngine->GetParagraphCount())
        return ListKind::None;
    const sal_Int16 nLevel = pEngine->GetParaAttrib(nPara, EE_PARA_OUTLLEVEL).GetValue();
    if (nLevel < 0)
        return ListKind::None;
    const SvxNumBulletItem& rBullet = pEngine->GetParaAttrib(nPara, EE_PARA_NUMBULLET);
    const SvxNumRule& rRule = rBullet.GetNumRule();
    const SvxNumberFormat* pFmt = rRule.Get(sal_uInt16(nLevel));
    if (!pFmt)
        return ListKind::None;
    if (pLevel)
        *pLevel = nLevel;
    if (pFmt->GetNumberingType() == SVX_NUM_CHAR_SPECIAL)
        return ListKind::Bullet;
    if (pFmt->GetNumberingType() == SVX_NUM_NUMBER_NONE)
        return ListKind::None;
    return ListKind::Numbered;
}

void GuideEditView::ApplyStyleToParagraph(sal_Int32 nPara, ParagraphStyle eStyle)
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return;
    if (nPara < 0 || nPara >= pEngine->GetParagraphCount())
        return;
    sal_Int32 nHeight = 240;
    FontWeight eWeight = WEIGHT_NORMAL;
    FontItalic eItalic = ITALIC_NONE;
    bool bMono = false;
    int nAbove = 0;
    int nBelow = 6;
    int nLeft = 0;
    int nRight = 0;
    int nFirst = 0;
    switch (eStyle)
    {
        case ParagraphStyle::Heading1:
            nHeight = 480;
            eWeight = WEIGHT_BOLD;
            nAbove = 12;
            nBelow = 6;
            break;
        case ParagraphStyle::Heading2:
            nHeight = 360;
            eWeight = WEIGHT_BOLD;
            nAbove = 10;
            nBelow = 4;
            break;
        case ParagraphStyle::Heading3:
            nHeight = 280;
            eWeight = WEIGHT_BOLD;
            nAbove = 8;
            nBelow = 3;
            break;
        case ParagraphStyle::Quote:
            eItalic = ITALIC_NORMAL;
            nAbove = 4;
            nBelow = 4;
            nLeft = 24;
            nRight = 12;
            break;
        case ParagraphStyle::Code:
            nHeight = 220;
            bMono = true;
            nAbove = 2;
            nBelow = 2;
            nLeft = 18;
            break;
        case ParagraphStyle::Normal:
            break;
    }

    SfxItemSet aItems(pEngine->GetEmptyItemSet());
    for (sal_uInt16 nWhich : { sal_uInt16(EE_CHAR_FONTHEIGHT), sal_uInt16(EE_CHAR_FONTHEIGHT_CJK),
                               sal_uInt16(EE_CHAR_FONTHEIGHT_CTL) })
        aItems.Put(SvxFontHeightItem(nHeight, 100, nWhich));
    for (sal_uInt16 nWhich : { sal_uInt16(EE_CHAR_WEIGHT), sal_uInt16(EE_CHAR_WEIGHT_CJK),
                               sal_uInt16(EE_CHAR_WEIGHT_CTL) })
        aItems.Put(SvxWeightItem(eWeight, nWhich));
    for (sal_uInt16 nWhich : { sal_uInt16(EE_CHAR_ITALIC), sal_uInt16(EE_CHAR_ITALIC_CJK),
                               sal_uInt16(EE_CHAR_ITALIC_CTL) })
        aItems.Put(SvxPostureItem(eItalic, nWhich));
    for (sal_uInt16 nWhich : { sal_uInt16(EE_CHAR_FONTINFO), sal_uInt16(EE_CHAR_FONTINFO_CJK),
                               sal_uInt16(EE_CHAR_FONTINFO_CTL) })
    {
        if (bMono)
            aItems.Put(SvxFontItem(FAMILY_MODERN, u"Liberation Mono"_ustr, u""_ustr, PITCH_FIXED,
                                   RTL_TEXTENCODING_DONTKNOW, nWhich));
        else
            aItems.Put(DefaultFontItem(*pEngine, nWhich));
    }
    aItems.Put(SvxULSpaceItem(static_cast<sal_uInt16>(PtToTwip(nAbove)),
                              static_cast<sal_uInt16>(PtToTwip(nBelow)), EE_PARA_ULSPACE));

    sal_Int16 nListLevel = 0;
    const ListKind eList = GetListInfo(nPara, &nListLevel);
    sal_Int32 nLeftTwip = PtToTwip(nLeft);
    if (eList != ListKind::None)
    {
        nLeftTwip = ListIndentTwip(nListLevel);
        nFirst = 0;
    }
    aItems.Put(SvxLRSpaceItem(SvxIndentValue::twips(nLeftTwip),
                              SvxIndentValue::twips(PtToTwip(nRight)),
                              SvxIndentValue::twips(PtToTwip(nFirst)), EE_PARA_LRSPACE));

    SfxItemSet aPara(pEngine->GetParaAttribs(nPara));
    aPara.Put(aItems);
    pEngine->SetParaAttribs(nPara, aPara);

    const sal_Int32 nLen = pEngine->GetTextLen(nPara);
    if (nLen > 0)
    {
        SfxItemSet aChar(pEngine->GetEmptyItemSet());
        aChar.Put(aItems);
        pEngine->QuickSetAttribs(aChar, ESelection(nPara, 0, nPara, nLen));
    }
}

void GuideEditView::ApplyParagraphStyle(ParagraphStyle eStyle)
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return;
    const auto [nFirst, nLast] = SelectedParagraphRange();
    if (nFirst > nLast)
        return;
    for (sal_Int32 nPara = nFirst; nPara <= nLast; ++nPara)
        ApplyStyleToParagraph(nPara, eStyle);
    Invalidate();
    NotifyChanged();
}

ParagraphStyle GuideEditView::CurrentParagraphStyle() const
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView || pEngine->GetParagraphCount() <= 0)
        return ParagraphStyle::Normal;
    ESelection aSel = pView->GetSelection();
    aSel.Adjust();
    const sal_Int32 nPara
        = std::clamp<sal_Int32>(aSel.start.nPara, 0, pEngine->GetParagraphCount() - 1);
    return ClassifyParagraph(*pEngine, nPara);
}

CharacterFormat GuideEditView::CurrentCharacterFormat() const
{
    CharacterFormat aFormat;
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine || !GetEditView())
        return aFormat;
    const SfxItemSet aCur = CurrentAttribs();
    if (const SvxFontItem* pFont
        = static_cast<const SvxFontItem*>(aCur.GetItem(EE_CHAR_FONTINFO, false)))
        aFormat.sFontFamily = pFont->GetFamilyName();
    if (aFormat.sFontFamily.isEmpty())
        aFormat.sFontFamily = static_cast<const SvxFontItem&>(
                                  pEngine->GetItemPool()->GetUserOrPoolDefaultItem(
                                      EE_CHAR_FONTINFO))
                                  .GetFamilyName();
    if (const SvxFontHeightItem* pHeight
        = static_cast<const SvxFontHeightItem*>(aCur.GetItem(EE_CHAR_FONTHEIGHT, false)))
        aFormat.nFontSizePt = std::max<sal_Int32>(1, TwipToPt(pHeight->GetHeight()));
    if (const SvxWeightItem* pWeight
        = static_cast<const SvxWeightItem*>(aCur.GetItem(EE_CHAR_WEIGHT, false)))
        aFormat.bBold = pWeight->GetWeight() >= WEIGHT_BOLD;
    if (const SvxPostureItem* pPosture
        = static_cast<const SvxPostureItem*>(aCur.GetItem(EE_CHAR_ITALIC, false)))
        aFormat.bItalic = pPosture->GetPosture() != ITALIC_NONE;
    if (const SvxUnderlineItem* pUnderline
        = static_cast<const SvxUnderlineItem*>(aCur.GetItem(EE_CHAR_UNDERLINE, false)))
        aFormat.bUnderline = pUnderline->GetLineStyle() != LINESTYLE_NONE;
    if (const SvxCrossedOutItem* pStrike
        = static_cast<const SvxCrossedOutItem*>(aCur.GetItem(EE_CHAR_STRIKEOUT, false)))
        aFormat.bStrikeout = pStrike->GetStrikeout() != STRIKEOUT_NONE;
    if (const SvxEscapementItem* pEsc
        = static_cast<const SvxEscapementItem*>(aCur.GetItem(EE_CHAR_ESCAPEMENT, false)))
    {
        if (pEsc->GetEscapement() == SvxEscapement::Superscript)
            aFormat.nEscapement = 1;
        else if (pEsc->GetEscapement() == SvxEscapement::Subscript)
            aFormat.nEscapement = 2;
    }
    if (const SvxColorItem* pColor
        = static_cast<const SvxColorItem*>(aCur.GetItem(EE_CHAR_COLOR, false)))
        aFormat.nTextColor = pColor->GetValue();
    if (const SvxColorItem* pBg
        = static_cast<const SvxColorItem*>(aCur.GetItem(EE_CHAR_BKGCOLOR, false)))
        aFormat.nBackgroundColor = pBg->GetValue();
    return aFormat;
}

void GuideEditView::ApplyCharacterFormat(const CharacterFormat& rFormat)
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine || !GetEditView())
        return;
    SfxItemSet aSet(pEngine->GetEmptyItemSet());
    const OUString aFamily = rFormat.sFontFamily.trim();
    if (!aFamily.isEmpty())
    {
        for (sal_uInt16 nWhich : { sal_uInt16(EE_CHAR_FONTINFO), sal_uInt16(EE_CHAR_FONTINFO_CJK),
                                   sal_uInt16(EE_CHAR_FONTINFO_CTL) })
            aSet.Put(SvxFontItem(FAMILY_DONTKNOW, aFamily, u""_ustr, PITCH_DONTKNOW,
                                 RTL_TEXTENCODING_DONTKNOW, nWhich));
    }
    const sal_Int32 nHeight = PtToTwip(std::clamp<sal_Int32>(rFormat.nFontSizePt, 4, 144));
    for (sal_uInt16 nWhich : { sal_uInt16(EE_CHAR_FONTHEIGHT), sal_uInt16(EE_CHAR_FONTHEIGHT_CJK),
                               sal_uInt16(EE_CHAR_FONTHEIGHT_CTL) })
        aSet.Put(SvxFontHeightItem(nHeight, 100, nWhich));
    for (sal_uInt16 nWhich : { sal_uInt16(EE_CHAR_WEIGHT), sal_uInt16(EE_CHAR_WEIGHT_CJK),
                               sal_uInt16(EE_CHAR_WEIGHT_CTL) })
        aSet.Put(SvxWeightItem(rFormat.bBold ? WEIGHT_BOLD : WEIGHT_NORMAL, nWhich));
    for (sal_uInt16 nWhich : { sal_uInt16(EE_CHAR_ITALIC), sal_uInt16(EE_CHAR_ITALIC_CJK),
                               sal_uInt16(EE_CHAR_ITALIC_CTL) })
        aSet.Put(SvxPostureItem(rFormat.bItalic ? ITALIC_NORMAL : ITALIC_NONE, nWhich));
    aSet.Put(SvxUnderlineItem(rFormat.bUnderline ? LINESTYLE_SINGLE : LINESTYLE_NONE,
                              EE_CHAR_UNDERLINE));
    aSet.Put(SvxCrossedOutItem(rFormat.bStrikeout ? STRIKEOUT_SINGLE : STRIKEOUT_NONE,
                               EE_CHAR_STRIKEOUT));
    const SvxEscapement eEsc = rFormat.nEscapement == 1 ? SvxEscapement::Superscript
                               : rFormat.nEscapement == 2 ? SvxEscapement::Subscript
                                                           : SvxEscapement::Off;
    aSet.Put(SvxEscapementItem(eEsc, EE_CHAR_ESCAPEMENT));
    aSet.Put(SvxColorItem(rFormat.nTextColor, EE_CHAR_COLOR));
    aSet.Put(SvxColorItem(rFormat.nBackgroundColor, EE_CHAR_BKGCOLOR));
    ApplyCharItems(aSet);
}

ParagraphFormat GuideEditView::CurrentParagraphFormat() const
{
    ParagraphFormat aFormat;
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView || pEngine->GetParagraphCount() <= 0)
        return aFormat;
    ESelection aSel = pView->GetSelection();
    aSel.Adjust();
    const sal_Int32 nPara
        = std::clamp<sal_Int32>(aSel.start.nPara, 0, pEngine->GetParagraphCount() - 1);
    const SvxAdjustItem& rAdj = pEngine->GetParaAttrib(nPara, EE_PARA_JUST);
    aFormat.nAlign = AlignmentFromAdjust(rAdj.GetAdjust());
    const SvxLRSpaceItem& rLR = pEngine->GetParaAttrib(nPara, EE_PARA_LRSPACE);
    aFormat.nLeftIndentPt = TwipToPt(rLR.ResolveTextLeft({}));
    aFormat.nRightIndentPt = TwipToPt(rLR.ResolveRight({}));
    aFormat.nFirstLineIndentPt = TwipToPt(rLR.ResolveTextFirstLineOffset({}));
    const SvxULSpaceItem& rUL = pEngine->GetParaAttrib(nPara, EE_PARA_ULSPACE);
    aFormat.nSpaceAbovePt = TwipToPt(rUL.GetUpper());
    aFormat.nSpaceBelowPt = TwipToPt(rUL.GetLower());
    const SvxLineSpacingItem& rLS = pEngine->GetParaAttrib(nPara, EE_PARA_SBL);
    aFormat.nLineSpacingPct = rLS.GetInterLineSpaceRule() == SvxInterLineSpaceRule::Prop
                                  ? rLS.GetPropLineSpace()
                                  : 100;
    return aFormat;
}

void GuideEditView::ApplyParagraphFormat(const ParagraphFormat& rFormat)
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return;
    const auto [nFirst, nLast] = SelectedParagraphRange();
    if (nFirst > nLast)
        return;
    for (sal_Int32 nPara = nFirst; nPara <= nLast; ++nPara)
    {
        SfxItemSet aPara(pEngine->GetParaAttribs(nPara));
        aPara.Put(SvxAdjustItem(AdjustFromAlignment(rFormat.nAlign), EE_PARA_JUST));
        sal_Int16 nListLevel = 0;
        const ListKind eList = GetListInfo(nPara, &nListLevel);
        const sal_Int32 nLeftTwip = eList != ListKind::None
                                        ? ListIndentTwip(nListLevel)
                                        : PtToTwip(rFormat.nLeftIndentPt);
        const sal_Int32 nFirstTwip = eList != ListKind::None
                                         ? 0
                                         : PtToTwip(rFormat.nFirstLineIndentPt);
        aPara.Put(SvxLRSpaceItem(SvxIndentValue::twips(nLeftTwip),
                                 SvxIndentValue::twips(PtToTwip(rFormat.nRightIndentPt)),
                                 SvxIndentValue::twips(nFirstTwip), EE_PARA_LRSPACE));
        aPara.Put(SvxULSpaceItem(
            static_cast<sal_uInt16>(PtToTwip(std::max(0, rFormat.nSpaceAbovePt))),
            static_cast<sal_uInt16>(PtToTwip(std::max(0, rFormat.nSpaceBelowPt))),
            EE_PARA_ULSPACE));
        SvxLineSpacingItem aLS(0, EE_PARA_SBL);
        aLS.SetPropLineSpace(
            static_cast<sal_uInt16>(std::clamp(rFormat.nLineSpacingPct, 50, 300)));
        aPara.Put(aLS);
        pEngine->SetParaAttribs(nPara, aPara);
    }
    Invalidate();
    NotifyChanged();
}

std::pair<sal_Int32, sal_Int32> GuideEditView::SelectedParagraphRange() const
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView || pEngine->GetParagraphCount() <= 0)
        return { 0, -1 };
    const sal_Int32 nCount = pEngine->GetParagraphCount();
    ESelection aSel = pView->GetSelection();
    aSel.Adjust();
    sal_Int32 nFirst = std::clamp<sal_Int32>(aSel.start.nPara, 0, nCount - 1);
    sal_Int32 nLast = std::clamp<sal_Int32>(aSel.end.nPara, nFirst, nCount - 1);
    if (aSel.end.nIndex == 0 && nLast > nFirst)
        --nLast;
    return { nFirst, nLast };
}

void GuideEditView::ApplyAlignment(int nAlign)
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return;
    const auto [nFirst, nLast] = SelectedParagraphRange();
    if (nFirst > nLast)
        return;
    for (sal_Int32 nPara = nFirst; nPara <= nLast; ++nPara)
    {
        SfxItemSet aPara(pEngine->GetParaAttribs(nPara));
        aPara.Put(SvxAdjustItem(AdjustFromAlignment(nAlign), EE_PARA_JUST));
        pEngine->SetParaAttribs(nPara, aPara);
    }
    Invalidate();
    NotifyChanged();
}

int GuideEditView::CurrentAlignment() const
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView || pEngine->GetParagraphCount() <= 0)
        return 0;
    ESelection aSel = pView->GetSelection();
    aSel.Adjust();
    const sal_Int32 nPara
        = std::clamp<sal_Int32>(aSel.start.nPara, 0, pEngine->GetParagraphCount() - 1);
    return AlignmentFromAdjust(pEngine->GetParaAttrib(nPara, EE_PARA_JUST).GetAdjust());
}

void GuideEditView::ChangeIndent(int nDelta)
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return;
    const auto [nFirst, nLast] = SelectedParagraphRange();
    if (nFirst > nLast)
        return;
    for (sal_Int32 nPara = nFirst; nPara <= nLast; ++nPara)
    {
        sal_Int16 nListLevel = 0;
        const ListKind eList = GetListInfo(nPara, &nListLevel);
        if (eList != ListKind::None)
        {
            const sal_Int16 nNewLevel = std::clamp<sal_Int16>(
                nListLevel + (nDelta > 0 ? 1 : -1), 0, 8);
            if (nNewLevel != nListLevel)
                ApplyListParagraph(nPara, eList, nNewLevel);
        }
        else
        {
            SvxLRSpaceItem aLR = static_cast<const SvxLRSpaceItem&>(
                pEngine->GetParaAttrib(nPara, EE_PARA_LRSPACE));
            const sal_Int32 nLeft = aLR.ResolveTextLeft({});
            const sal_Int32 nNewLeft
                = std::max<sal_Int32>(0, nLeft + (nDelta > 0 ? 360 : -360));
            if (nNewLeft != nLeft)
            {
                aLR.SetTextLeft(SvxIndentValue::twips(nNewLeft));
                SfxItemSet aPara(pEngine->GetParaAttribs(nPara));
                aPara.Put(aLR);
                pEngine->SetParaAttribs(nPara, aPara);
            }
        }
    }
    Invalidate();
    NotifyChanged();
}

void GuideEditView::ToggleBulletList()
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return;
    const auto [nFirst, nLast] = SelectedParagraphRange();
    if (nFirst > nLast)
        return;
    bool bAllBullet = true;
    for (sal_Int32 nPara = nFirst; nPara <= nLast; ++nPara)
    {
        if (GetListInfo(nPara) != ListKind::Bullet)
        {
            bAllBullet = false;
            break;
        }
    }
    for (sal_Int32 nPara = nFirst; nPara <= nLast; ++nPara)
    {
        sal_Int16 nLevel = 0;
        const ListKind eOld = GetListInfo(nPara, &nLevel);
        if (bAllBullet)
            ApplyListParagraph(nPara, ListKind::None, 0);
        else
            ApplyListParagraph(nPara, ListKind::Bullet, eOld != ListKind::None ? nLevel : 0);
    }
    Invalidate();
    NotifyChanged();
}

void GuideEditView::ToggleNumberedList()
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return;
    const auto [nFirst, nLast] = SelectedParagraphRange();
    if (nFirst > nLast)
        return;
    bool bAllNumbered = true;
    for (sal_Int32 nPara = nFirst; nPara <= nLast; ++nPara)
    {
        if (GetListInfo(nPara) != ListKind::Numbered)
        {
            bAllNumbered = false;
            break;
        }
    }
    for (sal_Int32 nPara = nFirst; nPara <= nLast; ++nPara)
    {
        sal_Int16 nLevel = 0;
        const ListKind eOld = GetListInfo(nPara, &nLevel);
        if (bAllNumbered)
            ApplyListParagraph(nPara, ListKind::None, 0);
        else
            ApplyListParagraph(nPara, ListKind::Numbered, eOld != ListKind::None ? nLevel : 0);
    }
    Invalidate();
    NotifyChanged();
}

ListKind GuideEditView::CurrentListKind() const
{
    const auto [nFirst, nLast] = SelectedParagraphRange();
    if (nFirst > nLast)
        return ListKind::None;
    return GetListInfo(nFirst);
}

sal_Int16 GuideEditView::CurrentListLevel() const
{
    const auto [nFirst, nLast] = SelectedParagraphRange();
    if (nFirst > nLast)
        return 0;
    sal_Int16 nLevel = 0;
    GetListInfo(nFirst, &nLevel);
    return nLevel;
}

void GuideEditView::InsertHorizontalRule()
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView || pEngine->GetParagraphCount() <= 0)
        return;
    ESelection aSel = pView->GetSelection();
    aSel.Adjust();
    const sal_Int32 nPara = std::clamp<sal_Int32>(
        aSel.start.nPara, 0, pEngine->GetParagraphCount() - 1);
    const sal_Int32 nInsert = nPara + 1;
    pEngine->InsertParagraph(nInsert, HorizontalRuleText());
    const sal_Int32 nAfter = nInsert + 1;
    if (nAfter >= pEngine->GetParagraphCount())
        pEngine->InsertParagraph(nAfter, OUString());
    pView->SetSelection(ESelection(nAfter, 0));
    pView->ShowCursor();
    Invalidate();
    NotifyChanged();
}

bool GuideEditView::IsHorizontalRuleParagraph(sal_Int32 nPara) const
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine || nPara < 0 || nPara >= pEngine->GetParagraphCount())
        return false;
    return IsHorizontalRuleText(pEngine->GetText(nPara));
}

bool GuideEditView::LoadImageGraphic(const OUString& rAssetPath, Graphic& rGraphic) const
{
    if (!m_aAssetProvider || rAssetPath.isEmpty())
        return false;
    const OString aData = m_aAssetProvider(rAssetPath);
    if (aData.isEmpty())
        return false;
    SvMemoryStream aStream(const_cast<char*>(aData.getStr()), aData.getLength(), StreamMode::READ);
    GraphicFilter aFilter;
    if (aFilter.ImportGraphic(rGraphic, u""_ustr, aStream) != ERRCODE_NONE)
        return false;
    return !rGraphic.IsNone();
}

Size GuideEditView::GetImageDisplaySize(const ImageRef& rImage) const
{
    Graphic aGraphic;
    if (!LoadImageGraphic(rImage.aPath, aGraphic))
        return Size();
    const Size aNaturalPx = aGraphic.GetSizePixel();
    if (aNaturalPx.Width() <= 0 || aNaturalPx.Height() <= 0)
        return Size();
    OutputDevice& rDev = EditViewOutputDevice();
    const Size aNaturalLog = rDev.PixelToLogic(aNaturalPx);
    sal_Int32 nWidth = aNaturalLog.Width();
    sal_Int32 nHeight = aNaturalLog.Height();
    if (rImage.nWidthPx > 0)
    {
        const sal_Int32 nRequested = rDev.PixelToLogic(Size(rImage.nWidthPx, 0)).Width();
        if (nRequested > 0)
        {
            nHeight = std::max<sal_Int32>(
                1, (aNaturalLog.Height() * nRequested + aNaturalLog.Width() / 2)
                       / aNaturalLog.Width());
            nWidth = nRequested;
        }
    }
    sal_Int32 nMaxWidth = 0;
    if (const EditView* pView = GetEditView())
        nMaxWidth = pView->GetOutputArea().GetSize().Width();
    if (nMaxWidth > 400)
        nMaxWidth -= 200;
    else
        nMaxWidth = 0;
    if (nMaxWidth > 0 && nWidth > nMaxWidth)
    {
        nHeight = std::max<sal_Int32>(1, (nHeight * nMaxWidth + nWidth / 2) / nWidth);
        nWidth = nMaxWidth;
    }
    return Size(nWidth, nHeight);
}

sal_Int32 GuideEditView::ImageReserveFontHeightPt(const Size& rLogicalSize, bool bCaption) const
{
    if (rLogicalSize.Height() <= 0)
        return 16;
    const sal_Int32 nContentTwips = rLogicalSize.Height() + (bCaption ? 280 : 40);
    const sal_Int32 nFontTwips = static_cast<sal_Int32>(
        (static_cast<double>(nContentTwips) / 1.36) + 0.5);
    return std::max<sal_Int32>(4, (nFontTwips + 19) / 20);
}

bool GuideEditView::GoToAnchor(const OUString& rAnchor)
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView || rAnchor.isEmpty())
        return false;
    const OUString aUrl = EncodeAnchorUrl(rAnchor);
    const sal_Int32 nCount = pEngine->GetParagraphCount();
    for (sal_Int32 nPara = 0; nPara < nCount; ++nPara)
    {
        std::vector<EECharAttrib> aAttrs;
        pEngine->GetCharAttribs(nPara, aAttrs);
        for (const EECharAttrib& rAttr : aAttrs)
        {
            if (!rAttr.pAttr || rAttr.pAttr->Which() != EE_FEATURE_FIELD)
                continue;
            const auto* pItem = static_cast<const SvxFieldItem*>(rAttr.pAttr);
            const auto* pUrl = dynamic_cast<const SvxURLField*>(pItem->GetField());
            if (pUrl && pUrl->GetURL() == aUrl)
            {
                pView->SetSelection(ESelection(nPara, rAttr.nStart + 1, nPara, rAttr.nStart + 1));
                pView->ShowCursor();
                Invalidate();
                return true;
            }
        }
    }
    return false;
}

void GuideEditView::InsertLink(const OUString& rText, const OUString& rTarget)
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView || rTarget.isEmpty())
        return;
    ESelection aSel = pView->GetSelection();
    aSel.Adjust();
    OUString aLabel = rText;
    if (aLabel.isEmpty())
        aLabel = pView->GetSelected();
    if (aLabel.isEmpty())
        aLabel = rTarget;
    const sal_Int32 nPara = aSel.start.nPara;
    const sal_Int32 nPos = aSel.start.nIndex;
    SvxFieldItem aField(SvxURLField(rTarget, aLabel, SvxURLFormat::Repr), EE_FEATURE_FIELD);
    pEngine->QuickInsertField(aField, aSel);
    pView->SetSelection(ESelection(nPara, nPos + 1, nPara, nPos + 1));
    pView->ShowCursor();
    Invalidate();
    NotifyChanged();
}

void GuideEditView::InsertAnchor(const OUString& rName)
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView || rName.isEmpty())
        return;
    ESelection aSel = pView->GetSelection();
    aSel.Adjust();
    const sal_Int32 nPara = aSel.start.nPara;
    const sal_Int32 nPos = aSel.start.nIndex;
    const OUString aUrl = EncodeAnchorUrl(rName);
    SvxFieldItem aField(SvxURLField(aUrl, OUString(), SvxURLFormat::Repr), EE_FEATURE_FIELD);
    pEngine->QuickInsertField(aField, ESelection(nPara, nPos, nPara, nPos));
    pView->SetSelection(ESelection(nPara, nPos + 1, nPara, nPos + 1));
    pView->ShowCursor();
    Invalidate();
    NotifyChanged();
}

void GuideEditView::InsertImage(const OUString& rAssetPath, const OUString& rCaption,
                                sal_Int32 nWidthPx)
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView || rAssetPath.isEmpty())
        return;
    ImageRef aImage;
    aImage.aPath = rAssetPath;
    aImage.aCaption = rCaption;
    aImage.nWidthPx = std::max<sal_Int32>(0, nWidthPx);
    ESelection aSel = pView->GetSelection();
    aSel.Adjust();
    sal_Int32 nPara = std::clamp<sal_Int32>(aSel.start.nPara, 0,
                                            std::max<sal_Int32>(0, pEngine->GetParagraphCount() - 1));
    sal_Int32 nPos = aSel.start.nIndex;
    if (pEngine->GetTextLen(nPara) > 0)
    {
        pEngine->InsertParagraph(nPara + 1, OUString());
        nPara = nPara + 1;
        nPos = 0;
        ApplyStyleToParagraph(nPara, ParagraphStyle::Normal);
    }
    else
    {
        aSel = ESelection(nPara, 0, nPara, pEngine->GetTextLen(nPara));
        nPos = 0;
    }
    const OUString aUrl = EncodeImageUrl(aImage);
    SvxFieldItem aField(SvxURLField(aUrl, OUString(), SvxURLFormat::Repr), EE_FEATURE_FIELD);
    pEngine->QuickInsertField(aField, ESelection(nPara, nPos, nPara, nPos));
    const Size aLogicalSize = GetImageDisplaySize(aImage);
    const sal_Int32 nHeightPt
        = ImageReserveFontHeightPt(aLogicalSize, !aImage.aCaption.isEmpty());
    SfxItemSet aChar(pEngine->GetEmptyItemSet());
    for (sal_uInt16 nWhich : { sal_uInt16(EE_CHAR_FONTHEIGHT), sal_uInt16(EE_CHAR_FONTHEIGHT_CJK),
                               sal_uInt16(EE_CHAR_FONTHEIGHT_CTL) })
        aChar.Put(SvxFontHeightItem(PtToTwip(nHeightPt), 100, nWhich));
    pEngine->QuickSetAttribs(aChar, ESelection(nPara, nPos, nPara, nPos + 1));
    pView->SetSelection(ESelection(nPara, nPos + 1, nPara, nPos + 1));
    pView->ShowCursor();
    Invalidate();
    NotifyChanged();
}

bool GuideEditView::MouseMove(const MouseEvent& rMEvt)
{
    EditView* pView = GetEditView();
    bool bLink = false;
    if (pView && !rMEvt.IsLeaveWindow())
    {
        OutputDevice& rDevice = EditViewOutputDevice();
        const Point aPos = rDevice.PixelToLogic(rMEvt.GetPosPixel());
        const SvxFieldItem* pItem = pView->GetField(aPos);
        if (pItem)
        {
            if (const auto* pUrl = dynamic_cast<const SvxURLField*>(pItem->GetField()))
            {
                const OUString& rUrl = pUrl->GetURL();
                bLink = !IsAnchorUrl(rUrl) && !IsImageUrl(rUrl);
            }
        }
    }
    if (bLink != m_bLinkCursor)
    {
        m_bLinkCursor = bLink;
        SetPointer(bLink ? PointerStyle::RefHand : PointerStyle::Arrow);
    }
    return WeldEditView::MouseMove(rMEvt);
}

bool GuideEditView::MouseButtonDown(const MouseEvent& rMEvt)
{
    m_bLinkPressed = false;
    m_sLinkPressedUrl.clear();
    EditView* pView = GetEditView();
    if (pView && rMEvt.IsLeft() && !rMEvt.IsMod2())
    {
        OutputDevice& rDevice = EditViewOutputDevice();
        const Point aPos = rDevice.PixelToLogic(rMEvt.GetPosPixel());
        sal_Int32 nPara = 0;
        sal_Int32 nPos = 0;
        const SvxFieldItem* pItem = pView->GetField(aPos, &nPara, &nPos);
        if (pItem)
        {
            if (const auto* pUrl = dynamic_cast<const SvxURLField*>(pItem->GetField()))
            {
                const bool bPseudo = IsAnchorUrl(pUrl->GetURL()) || IsImageUrl(pUrl->GetURL());
                if (!bPseudo && m_aLinkActivateHdl)
                {
                    m_bLinkPressed = true;
                    m_sLinkPressedUrl = pUrl->GetURL();
                }
                pView->SetSelection(ESelection(nPara, nPos, nPara, nPos + 1));
                pView->ShowCursor();
                Invalidate();
                NotifyChanged();
                return true;
            }
        }
    }
    return WeldEditView::MouseButtonDown(rMEvt);
}

bool GuideEditView::Command(const CommandEvent& rCEvt)
{
    if (rCEvt.GetCommand() != CommandEventId::ContextMenu)
        return WeldEditView::Command(rCEvt);
    EditView* pView = GetEditView();
    if (!pView || !m_aContextMenuHdl)
        return false;
    OutputDevice& rDevice = EditViewOutputDevice();
    const tools::Rectangle aVis = pView->GetVisArea();
    const tools::Rectangle aOut = pView->GetOutputArea();
    tools::Rectangle aPopup;
    if (rCEvt.IsMouseEvent())
    {
        const Point aPixel = rCEvt.GetMousePosPixel();
        aPopup = tools::Rectangle(aPixel, Size(1, 1));
        const Point aViewPos = rDevice.PixelToLogic(aPixel);
        const Point aDocPos(aViewPos.X() + aVis.Left() - aOut.Left(),
                            aViewPos.Y() + aVis.Top() - aOut.Top());
        const EPaM aPaM = pView->getEditEngine().FindDocPosition(aDocPos);
        if (aPaM != EPaM::NotFound())
        {
            ESelection aSel = pView->GetSelection();
            aSel.Adjust();
            bool bInsideSelection = false;
            if (aSel.HasRange())
            {
                const bool bAfterStart
                    = aPaM.nPara > aSel.start.nPara
                      || (aPaM.nPara == aSel.start.nPara && aPaM.nIndex >= aSel.start.nIndex);
                const bool bBeforeEnd
                    = aPaM.nPara < aSel.end.nPara
                      || (aPaM.nPara == aSel.end.nPara && aPaM.nIndex <= aSel.end.nIndex);
                bInsideSelection = bAfterStart && bBeforeEnd;
            }
            if (!bInsideSelection)
            {
                pView->SetSelection(ESelection(aPaM));
                pView->ShowCursor();
                Invalidate();
            }
        }
    }
    else
    {
        ESelection aSel = pView->GetSelection();
        aSel.Adjust();
        const tools::Rectangle aCursorDoc = pView->getEditEngine().GetCharacterBounds(aSel.end);
        if (!aCursorDoc.IsEmpty())
        {
            const Point aViewPos(aCursorDoc.Left() + aVis.Left() - aOut.Left(),
                                 aCursorDoc.Top() + aVis.Top() - aOut.Top());
            aPopup = rDevice.LogicToPixel(tools::Rectangle(aViewPos, aCursorDoc.GetSize()));
        }
        else
        {
            const Size aSize = GetOutputSizePixel();
            aPopup = tools::Rectangle(Point(aSize.Width() / 2, aSize.Height() / 2), Size(1, 1));
        }
    }
    m_aContextMenuHdl(aPopup);
    return true;
}

OUString GuideEditView::RequestHelp(tools::Rectangle& rHelpArea)
{
    EditView* pView = GetEditView();
    if (!pView)
        return {};
    OutputDevice& rDevice = EditViewOutputDevice();
    const Point aMousePixel = rHelpArea.TopLeft();
    const Point aPos = rDevice.PixelToLogic(aMousePixel);
    sal_Int32 nPara = 0;
    sal_Int32 nPos = 0;
    const SvxFieldItem* pItem = pView->GetField(aPos, &nPara, &nPos);
    if (!pItem)
        return {};
    const auto* pUrl = dynamic_cast<const SvxURLField*>(pItem->GetField());
    if (!pUrl)
        return {};
    const OUString aUrl = pUrl->GetURL();
    if (IsAnchorUrl(aUrl) || IsImageUrl(aUrl))
        return {};
    OUString aText = m_aLinkTooltipHdl ? m_aLinkTooltipHdl(aUrl) : aUrl;
    if (aText.isEmpty())
        return {};
    const tools::Rectangle aFieldDoc
        = pView->getEditEngine().GetCharacterBounds(EPaM(nPara, nPos));
    if (!aFieldDoc.IsEmpty())
    {
        const tools::Rectangle aOut = pView->GetOutputArea();
        const tools::Rectangle aVis = pView->GetVisArea();
        const Point aViewPos(aFieldDoc.Left() + aOut.Left() - aVis.Left(),
                             aFieldDoc.Top() + aOut.Top() - aVis.Top());
        rHelpArea = rDevice.LogicToPixel(tools::Rectangle(aViewPos, aFieldDoc.GetSize()));
        rHelpArea.expand(1);
    }
    else
        rHelpArea = tools::Rectangle(Point(aMousePixel.X() - 1, aMousePixel.Y() - 1), Size(3, 3));
    if (rHelpArea.Left() >= aMousePixel.X() || rHelpArea.Top() >= aMousePixel.Y()
        || rHelpArea.Right() <= aMousePixel.X() || rHelpArea.Bottom() <= aMousePixel.Y())
        rHelpArea = tools::Rectangle(Point(aMousePixel.X() - 1, aMousePixel.Y() - 1), Size(3, 3));
    return aText;
}

bool GuideEditView::MouseButtonUp(const MouseEvent& rMEvt)
{
    EditView* pView = GetEditView();
    if (pView && rMEvt.IsLeft() && !rMEvt.IsMod2())
    {
        OutputDevice& rDevice = EditViewOutputDevice();
        const Point aPos = rDevice.PixelToLogic(rMEvt.GetPosPixel());
        sal_Int32 nPara = 0;
        sal_Int32 nPos = 0;
        const SvxFieldItem* pItem = pView->GetField(aPos, &nPara, &nPos);
        if (pItem)
        {
            if (const auto* pUrl = dynamic_cast<const SvxURLField*>(pItem->GetField()))
            {
                const bool bPseudo = IsAnchorUrl(pUrl->GetURL()) || IsImageUrl(pUrl->GetURL());
                const bool bActivate = !bPseudo && m_bLinkPressed
                                       && m_sLinkPressedUrl == pUrl->GetURL()
                                       && m_aLinkActivateHdl != nullptr;
                const OUString aUrl = pUrl->GetURL();
                m_bLinkPressed = false;
                m_sLinkPressedUrl.clear();
                if (bActivate)
                {
                    m_aLinkActivateHdl(aUrl);
                }
                return true;
            }
        }
    }
    m_bLinkPressed = false;
    m_sLinkPressedUrl.clear();
    return WeldEditView::MouseButtonUp(rMEvt);
}

void GuideEditView::PaintImages(vcl::RenderContext& rRenderContext)
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView)
        return;
    const sal_Int32 nCount = pEngine->GetParagraphCount();
    for (sal_Int32 nPara = 0; nPara < nCount; ++nPara)
    {
        if (pEngine->GetTextLen(nPara) <= 0)
            continue;
        std::vector<EECharAttrib> aAttrs;
        pEngine->GetCharAttribs(nPara, aAttrs);
        for (const EECharAttrib& rAttr : aAttrs)
        {
            if (!rAttr.pAttr || rAttr.pAttr->Which() != EE_FEATURE_FIELD)
                continue;
            const auto* pItem = static_cast<const SvxFieldItem*>(rAttr.pAttr);
            const auto* pUrl = dynamic_cast<const SvxURLField*>(pItem->GetField());
            if (!pUrl || !IsImageUrl(pUrl->GetURL()))
                continue;
            ImageRef aImage;
            if (!DecodeImageUrl(pUrl->GetURL(), aImage))
                continue;
            Graphic aGraphic;
            if (!LoadImageGraphic(aImage.aPath, aGraphic))
                continue;
            const Size aDrawSize = GetImageDisplaySize(aImage);
            if (aDrawSize.Width() <= 0 || aDrawSize.Height() <= 0)
                continue;
            const Point aPos = pView->GetWindowPosTopLeft(nPara);
            const tools::Rectangle aImageRect(aPos, aDrawSize);
            if (!aImageRect.Overlaps(tools::Rectangle(Point(0, 0), pView->GetOutputArea().GetSize())))
                continue;
            aGraphic.Draw(rRenderContext, aPos, aDrawSize);
            if (!aImage.aCaption.isEmpty())
            {
                const StyleSettings& rStyle = Application::GetSettings().GetStyleSettings();
                vcl::Font aFont = rStyle.GetAppFont();
                aFont.SetFontHeight(9);
                aFont.SetWeight(WEIGHT_NORMAL);
                aFont.SetItalic(ITALIC_NONE);
                rRenderContext.SetFont(aFont);
                rRenderContext.SetTextColor(rStyle.GetFieldTextColor());
                rRenderContext.DrawText(Point(aPos.X(), aPos.Y() + aDrawSize.Height() + 180),
                                        aImage.aCaption);
            }
        }
    }
}

void GuideEditView::InsertPlainText(const OUString& rText)
{
    EditView* pView = GetEditView();
    if (!pView || rText.isEmpty())
        return;
    pView->InsertText(rText);
    Invalidate();
    NotifyChanged();
}

void GuideEditView::UndoEdit()
{
    if (EditView* pView = GetEditView())
        pView->Undo();
    Invalidate();
    NotifyChanged();
}

void GuideEditView::RedoEdit()
{
    if (EditView* pView = GetEditView())
        pView->Redo();
    Invalidate();
    NotifyChanged();
}

void GuideEditView::CutSelection()
{
    if (EditView* pView = GetEditView())
        pView->Cut();
    Invalidate();
    NotifyChanged();
}

void GuideEditView::CopySelection()
{
    if (EditView* pView = GetEditView())
        pView->Copy();
}

void GuideEditView::PasteSelection()
{
    if (EditView* pView = GetEditView())
        pView->Paste();
    Invalidate();
    NotifyChanged();
}

void GuideEditView::SelectAllText()
{
    if (EditView* pView = GetEditView())
    {
        pView->SetSelection(ESelection::All());
        Invalidate();
        NotifyChanged();
    }
}

OUString GuideEditView::SelectedText() const
{
    EditView* pView = GetEditView();
    return pView ? pView->GetSelected() : OUString();
}

bool GuideEditView::SelectionMatches(const OUString& rNeedle, const FindOptions& rOptions) const
{
    EditView* pView = GetEditView();
    if (!pView || !pView->HasSelection() || rNeedle.isEmpty())
        return false;
    const OUString aSelected = pView->GetSelected();
    if (aSelected.getLength() != rNeedle.getLength())
        return false;
    bool bMatch = false;
    ForEachMatch(aSelected, rNeedle, rOptions,
                 [&](sal_Int32 nStart, sal_Int32 nEnd)
                 {
                     if (nStart == 0 && nEnd == aSelected.getLength())
                     {
                         bMatch = true;
                         return true;
                     }
                     return false;
                 });
    return bMatch;
}

bool GuideEditView::Find(const OUString& rNeedle, bool bBackward, const FindOptions& rOptions)
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView || rNeedle.isEmpty())
        return false;
    const sal_Int32 nCount = pEngine->GetParagraphCount();
    if (nCount <= 0)
        return false;
    ESelection aSel = pView->GetSelection();
    aSel.Adjust();
    sal_Int32 nFromPara = bBackward ? aSel.start.nPara : aSel.end.nPara;
    sal_Int32 nFromIndex = bBackward ? aSel.start.nIndex : aSel.end.nIndex;
    nFromPara = std::clamp<sal_Int32>(nFromPara, 0, nCount - 1);
    nFromIndex = std::max<sal_Int32>(0, nFromIndex);
    for (sal_Int32 nStep = 0; nStep <= nCount; ++nStep)
    {
        sal_Int32 nPara;
        if (!bBackward)
            nPara = (nFromPara + nStep) % nCount;
        else
            nPara = ((nFromPara - nStep) % nCount + nCount) % nCount;
        const OUString aText = pEngine->GetText(nPara);
        if (aText.isEmpty())
            continue;
        bool bFound = false;
        sal_Int32 nFoundStart = 0;
        sal_Int32 nFoundEnd = 0;
        ForEachMatch(aText, rNeedle, rOptions,
                     [&](sal_Int32 nStart, sal_Int32 nEnd)
                     {
                         bool bAccept = true;
                         if (nStep == 0)
                             bAccept = bBackward ? (nEnd <= nFromIndex) : (nStart >= nFromIndex);
                         else if (nStep == nCount)
                             bAccept = bBackward ? (nEnd > nFromIndex) : (nStart < nFromIndex);
                         if (!bAccept)
                             return false;
                         bFound = true;
                         nFoundStart = nStart;
                         nFoundEnd = nEnd;
                         return !bBackward;
                     });
        if (bFound)
        {
            pView->SetSelection(ESelection(nPara, nFoundStart, nPara, nFoundEnd));
            pView->ShowCursor();
            Invalidate();
            NotifyChanged();
            return true;
        }
    }
    return false;
}

void GuideEditView::ReplaceSelection(const OUString& rReplacement)
{
    EditView* pView = GetEditView();
    if (!pView)
        return;
    pView->InsertText(rReplacement);
    Invalidate();
    NotifyChanged();
}

int GuideEditView::ReplaceAll(const OUString& rNeedle, const OUString& rReplacement,
                              const FindOptions& rOptions)
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView || rNeedle.isEmpty())
        return 0;
    struct Match
    {
        sal_Int32 nPara;
        sal_Int32 nStart;
        sal_Int32 nEnd;
    };
    std::vector<Match> aMatches;
    const sal_Int32 nCount = pEngine->GetParagraphCount();
    for (sal_Int32 nPara = 0; nPara < nCount; ++nPara)
    {
        const OUString aText = pEngine->GetText(nPara);
        ForEachMatch(aText, rNeedle, rOptions,
                     [&](sal_Int32 nStart, sal_Int32 nEnd)
                     {
                         aMatches.push_back({ nPara, nStart, nEnd });
                         return false;
                     });
    }
    if (aMatches.empty())
        return 0;
    for (auto it = aMatches.rbegin(); it != aMatches.rend(); ++it)
    {
        pView->SetSelection(ESelection(it->nPara, it->nStart, it->nPara, it->nEnd));
        pView->InsertText(rReplacement);
    }
    Invalidate();
    NotifyChanged();
    return static_cast<int>(aMatches.size());
}

OUString GuideEditView::ToHtml(const LinkResolver& rResolver) const
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return OUString();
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

    const sal_Int32 nCount = pEngine->GetParagraphCount();
    for (sal_Int32 nPara = 0; nPara < nCount; ++nPara)
    {
        const OUString aText = RawParagraphText(*pEngine, nPara);
        if (IsHorizontalRuleText(aText))
        {
            closeAllLists();
            aHtml.append("<hr>");
            continue;
        }
        sal_Int16 nLevel = 0;
        const ListKind eList = GetListInfo(nPara, &nLevel);
        if (eList != ListKind::None)
        {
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
            const OUString aCss = ParagraphCss(*pEngine, nPara, true);
            if (!aCss.isEmpty())
                aHtml.append(u" style=\"" + EscapeHtmlAttr(aCss) + u"\""_ustr);
            aHtml.append(">");
            aLists.back().bItemOpen = true;
            AppendInlineHtml(aHtml, *pEngine, nPara, aText, rResolver);
            continue;
        }
        closeAllLists();

        if (aText.getLength() == 1)
        {
            std::vector<EECharAttrib> aFieldAttrs;
            pEngine->GetCharAttribs(nPara, aFieldAttrs);
            ImageRef aImage;
            bool bImage = false;
            for (const EECharAttrib& rAttr : aFieldAttrs)
            {
                if (!rAttr.pAttr || rAttr.pAttr->Which() != EE_FEATURE_FIELD
                    || rAttr.nStart != 0 || rAttr.nEnd != 1)
                    continue;
                const auto* pItem = static_cast<const SvxFieldItem*>(rAttr.pAttr);
                const auto* pUrl = dynamic_cast<const SvxURLField*>(pItem->GetField());
                if (pUrl && IsImageUrl(pUrl->GetURL()) && DecodeImageUrl(pUrl->GetURL(), aImage))
                    bImage = true;
            }
            if (bImage && !aImage.aCaption.isEmpty())
            {
                aHtml.append("<figure><img src=\"");
                aHtml.append(EscapeHtmlAttr(aImage.aPath));
                aHtml.append("\" alt=\"");
                aHtml.append(EscapeHtmlAttr(aImage.aCaption));
                aHtml.append("\"");
                if (aImage.nWidthPx > 0)
                    aHtml.append(u" width=\"" + OUString::number(aImage.nWidthPx) + u"\""_ustr);
                aHtml.append("><figcaption>");
                aHtml.append(EscapeHtmlText(aImage.aCaption));
                aHtml.append("</figcaption></figure>");
                continue;
            }
        }

        const ParagraphStyle eStyle = ClassifyParagraph(*pEngine, nPara);
        const char* pTag = "p";
        switch (eStyle)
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
        const OUString aCss = ParagraphCss(*pEngine, nPara, false);
        if (!aCss.isEmpty())
            aHtml.append(u" style=\"" + EscapeHtmlAttr(aCss) + u"\""_ustr);
        aHtml.append(">");
        AppendInlineHtml(aHtml, *pEngine, nPara, aText, rResolver);
        aHtml.append(u"</"_ustr + OUString::createFromAscii(pTag) + u">"_ustr);
    }
    closeAllLists();
    return aHtml.makeStringAndClear();
}

void GuideEditView::EditViewSelectionChange()
{
    WeldEditView::EditViewSelectionChange();
    NotifyChanged();
}

void GuideEditView::EditViewScrollStateChange()
{
    if (m_aScrollChangeHdl)
        m_aScrollChangeHdl();
}

void GuideEditView::ScrollToTop()
{
    EditView* pView = GetEditView();
    if (!pView)
        return;
    const tools::Rectangle aVis = pView->GetVisArea();
    if (aVis.Top() == 0 && aVis.Left() == 0)
        return;
    pView->SetVisArea(tools::Rectangle(Point(0, 0), aVis.GetSize()));
    pView->Invalidate();
}

bool GuideEditView::KeyInput(const KeyEvent& rKEvt)
{
    const vcl::KeyCode aCode = rKEvt.GetKeyCode();
    if (aCode.GetCode() == KEY_F3 && !aCode.IsMod1() && !aCode.IsMod2() && m_aFindKeyHdl)
    {
        m_aFindKeyHdl(aCode.IsShift());
        return true;
    }
    return WeldEditView::KeyInput(rKEvt);
}

void GuideEditView::EditViewInvalidate(const tools::Rectangle& /*rRect*/)
{
    Invalidate();
}

void GuideEditView::Paint(vcl::RenderContext& rRenderContext, const tools::Rectangle& rRect)
{
    WeldEditView::Paint(rRenderContext, rRect);
    PaintImages(rRenderContext);
    PaintListMarkers(rRenderContext);
}

void GuideEditView::PaintListMarkers(vcl::RenderContext& rRenderContext)
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView)
        return;
    const sal_Int32 nCount = pEngine->GetParagraphCount();
    if (nCount <= 0)
        return;
    const StyleSettings& rStyle = Application::GetSettings().GetStyleSettings();
    vcl::Font aFont = rStyle.GetAppFont();
    aFont.SetWeight(WEIGHT_NORMAL);
    aFont.SetItalic(ITALIC_NONE);
    aFont.SetAlignment(ALIGN_BASELINE);
    rRenderContext.SetTextColor(rStyle.GetFieldTextColor());
    for (sal_Int32 nPara = 0; nPara < nCount; ++nPara)
    {
        sal_Int16 nLevel = 0;
        const ListKind eKind = GetListInfo(nPara, &nLevel);
        if (eKind == ListKind::None)
            continue;
        const Point aPos = pView->GetWindowPosTopLeft(nPara);
        sal_Int32 nFontHeight = 240;
        const SfxItemSet aParaAttrs = pEngine->GetAttribs(nPara, 0, 0);
        if (const SvxFontHeightItem* pHeight
            = static_cast<const SvxFontHeightItem*>(aParaAttrs.GetItem(EE_CHAR_FONTHEIGHT, false)))
            nFontHeight = pHeight->GetHeight();
        aFont.SetFontHeight(std::max<sal_Int32>(6, TwipToPt(nFontHeight)));
        rRenderContext.SetFont(aFont);
        OUString aMarker;
        if (eKind == ListKind::Bullet)
        {
            const sal_UCS4 cBullet = BulletCodePoint(nLevel);
            aMarker = OUString(&cBullet, 1);
        }
        else
        {
            sal_Int32 nNumber = 1;
            for (sal_Int32 nPrev = nPara - 1; nPrev >= 0; --nPrev)
            {
                sal_Int16 nPrevLevel = 0;
                const ListKind ePrev = GetListInfo(nPrev, &nPrevLevel);
                if (ePrev != ListKind::Numbered)
                    break;
                if (nPrevLevel == nLevel)
                    ++nNumber;
                else if (nPrevLevel < nLevel)
                    break;
            }
            aMarker = OUString::number(nNumber) + u"."_ustr;
        }
        const tools::Long nWidth = rRenderContext.GetTextWidth(aMarker);
        tools::Long nX = aPos.X() - 360 - nWidth;
        if (nX < 0)
            nX = 0;
        const tools::Long nBaseline = aPos.Y() + static_cast<tools::Long>(nFontHeight) * 4 / 5;
        rRenderContext.DrawText(Point(nX, nBaseline), aMarker);
    }
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
