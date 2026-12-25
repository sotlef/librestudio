/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideeditor.hxx"

#include <editeng/eeitem.hxx>
#include <editeng/fhgtitem.hxx>
#include <editeng/postitem.hxx>
#include <editeng/udlnitem.hxx>
#include <editeng/wghtitem.hxx>
#include <svl/itemset.hxx>
#include <rtl/ustrbuf.hxx>
#include <tools/stream.hxx>
#include <vcl/svapp.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/DrawingArea.hxx>

#include <algorithm>
#include <vector>

namespace guide
{
namespace
{
OUString EscapeHtml(const OUString& rText)
{
    OUStringBuffer aOut;
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        const sal_Unicode c = rText[i];
        switch (c)
        {
            case u'&': aOut.append("&amp;"); break;
            case u'<': aOut.append("&lt;"); break;
            case u'>': aOut.append("&gt;"); break;
            case u'"': aOut.append("&quot;"); break;
            default: aOut.append(c); break;
        }
    }
    return aOut.makeStringAndClear();
}
}

GuideEditView::GuideEditView() { SetAcceptsTab(true); }

GuideEditView::~GuideEditView() = default;

void GuideEditView::makeEditEngine()
{
    WeldEditView::makeEditEngine();
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return;
    SfxItemPool* pPool = pEngine->GetItemPool();
    if (!pPool)
        return;
    pPool->SetUserDefaultItem(SvxFontHeightItem(240, 100, EE_CHAR_FONTHEIGHT));
    pPool->SetUserDefaultItem(SvxFontHeightItem(240, 100, EE_CHAR_FONTHEIGHT_CJK));
    pPool->SetUserDefaultItem(SvxFontHeightItem(240, 100, EE_CHAR_FONTHEIGHT_CTL));
}

void GuideEditView::LoadRtf(const OUString& rRtf)
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return;
    // Reading a document drops the paragraphs the view's selection still points
    // at, and layout notifications sent in the middle of the read would query
    // accessibility for a selection that no longer exists. Hold layout until the
    // new text and a valid caret are in place.
    const bool bWasUpdateLayout = pEngine->SetUpdateLayout(false);
    pEngine->EnableUndo(false);
    if (!rRtf.isEmpty())
    {
        const OString aBytes = OUStringToOString(rRtf, RTL_TEXTENCODING_UTF8);
        SvMemoryStream aStream(const_cast<char*>(aBytes.getStr()), aBytes.getLength(),
                               StreamMode::READ);
        pEngine->Read(aStream, u""_ustr, EETextFormat::Rtf);
    }
    else
    {
        pEngine->SetText(OUString());
        pEngine->SetParaAttribs(0, pEngine->GetEmptyItemSet());
    }
    pEngine->EnableUndo(true);
    pEngine->ClearModifyFlag();
    if (EditView* pView = GetEditView())
        pView->SetSelection(ESelection(0, 0));
    pEngine->SetUpdateLayout(bWasUpdateLayout);
    Invalidate();
}

OUString GuideEditView::SaveRtf() const
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return OUString();
    SvMemoryStream aStream;
    pEngine->Write(aStream, EETextFormat::Rtf);
    const std::size_t nLen = aStream.TellEnd();
    const char* pData = static_cast<const char*>(aStream.GetData());
    return OUString::fromUtf8(OString(pData, nLen));
}

void GuideEditView::SetPlainText(const OUString& rText)
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return;
    pEngine->SetText(rText);
    pEngine->ClearModifyFlag();
    if (EditView* pView = GetEditView())
        pView->SetSelection(ESelection(0, 0));
    Invalidate();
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

void GuideEditView::ApplyHeading(int nLevel)
{
    EditEngine* pEngine = GetEditEngine();
    EditView* pView = GetEditView();
    if (!pEngine || !pView)
        return;
    const sal_Int32 nHeight = nLevel == 1 ? 480 : nLevel == 2 ? 360 : 240;
    const FontWeight eWeight = nLevel ? WEIGHT_BOLD : WEIGHT_NORMAL;
    SfxItemSet aSet(pEngine->GetEmptyItemSet());
    aSet.Put(SvxFontHeightItem(nHeight, 100, EE_CHAR_FONTHEIGHT));
    aSet.Put(SvxFontHeightItem(nHeight, 100, EE_CHAR_FONTHEIGHT_CJK));
    aSet.Put(SvxFontHeightItem(nHeight, 100, EE_CHAR_FONTHEIGHT_CTL));
    aSet.Put(SvxWeightItem(eWeight, EE_CHAR_WEIGHT));
    ESelection aSel = pView->GetSelection();
    aSel.Adjust();
    sal_Int32 nFirst = aSel.start.nPara;
    sal_Int32 nLast = aSel.end.nPara;
    if (aSel.end.nIndex == 0 && nLast > nFirst)
        --nLast;
    const sal_Int32 nCount = pEngine->GetParagraphCount();
    nFirst = std::clamp<sal_Int32>(nFirst, 0, nCount - 1);
    nLast = std::clamp<sal_Int32>(nLast, nFirst, nCount - 1);
    for (sal_Int32 nPara = nFirst; nPara <= nLast; ++nPara)
    {
        const OUString aText = pEngine->GetText(nPara);
        pEngine->QuickSetAttribs(aSet, ESelection(nPara, 0, nPara, aText.getLength()));
    }
    Invalidate();
}

void GuideEditView::UndoEdit()
{
    if (EditView* pView = GetEditView())
        pView->Undo();
    Invalidate();
}

void GuideEditView::RedoEdit()
{
    if (EditView* pView = GetEditView())
        pView->Redo();
    Invalidate();
}

void GuideEditView::CutSelection()
{
    if (EditView* pView = GetEditView())
        pView->Cut();
    Invalidate();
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
}

void GuideEditView::SelectAllText()
{
    if (EditView* pView = GetEditView())
    {
        pView->SetSelection(ESelection::All());
        Invalidate();
    }
}

OUString GuideEditView::ToHtml() const
{
    EditEngine* pEngine = GetEditEngine();
    if (!pEngine)
        return OUString();
    OUString aHtml;
    const sal_Int32 nCount = pEngine->GetParagraphCount();
    for (sal_Int32 nPara = 0; nPara < nCount; ++nPara)
    {
        const OUString aText = pEngine->GetText(nPara);
        const sal_Int32 nLen = aText.getLength();
        const SfxItemSet aParaSet = pEngine->GetAttribs(nPara, 0, nLen);
        const SvxFontHeightItem* pHeight
            = static_cast<const SvxFontHeightItem*>(aParaSet.GetItem(EE_CHAR_FONTHEIGHT, false));
        const sal_Int32 nHeight = pHeight ? static_cast<sal_Int32>(pHeight->GetHeight()) : 240;
        const char* pTag = nHeight >= 420 ? "h1" : nHeight >= 320 ? "h2" : "p";
        aHtml += OUString::createFromAscii("<") + OUString::createFromAscii(pTag) + ">";

        std::vector<sal_Int32> aBreaks{ 0, nLen };
        std::vector<EECharAttrib> aAttrs;
        pEngine->GetCharAttribs(nPara, aAttrs);
        for (const EECharAttrib& rAttr : aAttrs)
        {
            const sal_Int32 nStart = std::clamp<sal_Int32>(rAttr.nStart, 0, nLen);
            const sal_Int32 nEnd = std::clamp<sal_Int32>(rAttr.nEnd, 0, nLen);
            aBreaks.push_back(nStart);
            aBreaks.push_back(nEnd);
        }
        std::sort(aBreaks.begin(), aBreaks.end());
        aBreaks.erase(std::unique(aBreaks.begin(), aBreaks.end()), aBreaks.end());
        for (size_t i = 0; i + 1 < aBreaks.size(); ++i)
        {
            const sal_Int32 nStart = aBreaks[i];
            const sal_Int32 nEnd = aBreaks[i + 1];
            if (nEnd <= nStart)
                continue;
            const SfxItemSet aSet = pEngine->GetAttribs(nPara, nStart, nEnd);
            const SvxWeightItem* pWeight
                = static_cast<const SvxWeightItem*>(aSet.GetItem(EE_CHAR_WEIGHT, false));
            const SvxPostureItem* pPosture
                = static_cast<const SvxPostureItem*>(aSet.GetItem(EE_CHAR_ITALIC, false));
            const SvxUnderlineItem* pUnderline
                = static_cast<const SvxUnderlineItem*>(aSet.GetItem(EE_CHAR_UNDERLINE, false));
            if (pWeight && pWeight->GetWeight() >= WEIGHT_BOLD)
                aHtml += u"<strong>"_ustr;
            if (pPosture && pPosture->GetPosture() != ITALIC_NONE)
                aHtml += u"<em>"_ustr;
            if (pUnderline && pUnderline->GetLineStyle() != LINESTYLE_NONE)
                aHtml += u"<u>"_ustr;
            aHtml += EscapeHtml(aText.copy(nStart, nEnd - nStart));
            if (pUnderline && pUnderline->GetLineStyle() != LINESTYLE_NONE)
                aHtml += u"</u>"_ustr;
            if (pPosture && pPosture->GetPosture() != ITALIC_NONE)
                aHtml += u"</em>"_ustr;
            if (pWeight && pWeight->GetWeight() >= WEIGHT_BOLD)
                aHtml += u"</strong>"_ustr;
        }
        aHtml += OUString::createFromAscii("</") + OUString::createFromAscii(pTag) + ">";
    }
    return aHtml;
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
