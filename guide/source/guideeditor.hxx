/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "guidefields.hxx"
#include "guidetypes.hxx"

#include <svx/weldeditview.hxx>
#include <tools/color.hxx>
#include <tools/gen.hxx>

#include <functional>
#include <utility>
#include <vector>

class Graphic;
class EditEngine;

namespace guide
{
OUString RawParagraphText(const EditEngine& rEngine, sal_Int32 nPara);

struct CharacterFormat
{
    OUString sFontFamily;
    sal_Int32 nFontSizePt = 12;
    bool bBold = false;
    bool bItalic = false;
    bool bUnderline = false;
    bool bStrikeout = false;
    int nEscapement = 0;
    Color nTextColor = COL_AUTO;
    Color nBackgroundColor = COL_AUTO;
};

struct ParagraphFormat
{
    int nAlign = 0;
    int nLeftIndentPt = 0;
    int nRightIndentPt = 0;
    int nFirstLineIndentPt = 0;
    int nSpaceAbovePt = 0;
    int nSpaceBelowPt = 0;
    int nLineSpacingPct = 100;
};

class GuideEditView final : public WeldEditView
{
public:
    GuideEditView();
    ~GuideEditView() override;

    void SetChangeHdl(std::function<void()> aHdl) { m_aChangeHdl = std::move(aHdl); }
    void SetFindKeyHdl(std::function<void(bool)> aHdl) { m_aFindKeyHdl = std::move(aHdl); }
    void SetAssetProvider(std::function<OString(const OUString&)> aHdl)
    {
        m_aAssetProvider = std::move(aHdl);
    }
    void SetLinkActivateHdl(std::function<void(const OUString&)> aHdl)
    {
        m_aLinkActivateHdl = std::move(aHdl);
    }
    void SetScrollChangeHdl(std::function<void()> aHdl)
    {
        m_aScrollChangeHdl = std::move(aHdl);
    }

    void LoadMarkdown(const OUString& rMarkdown);
    OUString SaveMarkdown() const;
    bool GoToAnchor(const OUString& rAnchor);
    void InsertLink(const OUString& rText, const OUString& rTarget);
    void InsertAnchor(const OUString& rName);
    void InsertImage(const OUString& rAssetPath, const OUString& rCaption, sal_Int32 nWidthPx);
    void ScrollToTop();

    void ToggleBold();
    void ToggleItalic();
    void ToggleUnderline();
    void ToggleStrikeout();
    void ToggleSuperscript();
    void ToggleSubscript();
    void ApplyParagraphStyle(ParagraphStyle eStyle);

    ParagraphStyle CurrentParagraphStyle() const;
    bool IsBold() const;
    bool IsItalic() const;
    bool IsUnderline() const;
    bool IsStrikeout() const;
    bool IsSuperscript() const;
    bool IsSubscript() const;

    CharacterFormat CurrentCharacterFormat() const;
    void ApplyCharacterFormat(const CharacterFormat& rFormat);
    ParagraphFormat CurrentParagraphFormat() const;
    void ApplyParagraphFormat(const ParagraphFormat& rFormat);

    void ApplyAlignment(int nAlign);
    int CurrentAlignment() const;
    void ChangeIndent(int nDelta);
    void ToggleBulletList();
    void ToggleNumberedList();
    ListKind CurrentListKind() const;
    sal_Int16 CurrentListLevel() const;
    void InsertHorizontalRule();
    void InsertPlainText(const OUString& rText);

    void UndoEdit();
    void RedoEdit();
    void CutSelection();
    void CopySelection();
    void PasteSelection();
    void SelectAllText();

    OUString SelectedText() const;
    bool Find(const OUString& rNeedle, bool bBackward, const FindOptions& rOptions);
    bool SelectionMatches(const OUString& rNeedle, const FindOptions& rOptions) const;
    void ReplaceSelection(const OUString& rReplacement);
    int ReplaceAll(const OUString& rNeedle, const OUString& rReplacement,
                   const FindOptions& rOptions);

    using LinkResolver = std::function<OUString(const OUString&)>;
    OUString ToHtml(const LinkResolver& rResolver = {}) const;

protected:
    void makeEditEngine() override;

public:
    void Paint(vcl::RenderContext& rRenderContext, const tools::Rectangle& rRect) override;
    bool KeyInput(const KeyEvent& rKEvt) override;
    bool MouseButtonDown(const MouseEvent& rMEvt) override;

protected:
    void EditViewSelectionChange() override;
    void EditViewInvalidate(const tools::Rectangle& rRect) override;
    void EditViewScrollStateChange() override;

private:
    ParagraphStyle StyleOfParagraph(sal_Int32 nPara) const;
    SfxItemSet CurrentAttribs() const;
    void ApplyCharItem(const SfxPoolItem& rItem);
    void ApplyCharItems(const SfxItemSet& rSet);
    void NotifyChanged();
    std::pair<sal_Int32, sal_Int32> SelectedParagraphRange() const;
    ListKind GetListInfo(sal_Int32 nPara, sal_Int16* pLevel = nullptr) const;
    void ApplyListParagraph(sal_Int32 nPara, ListKind eKind, sal_Int16 nLevel);
    void PaintListMarkers(vcl::RenderContext& rRenderContext);
    void PaintImages(vcl::RenderContext& rRenderContext);
    bool LoadImageGraphic(const OUString& rAssetPath, Graphic& rGraphic) const;
    Size GetImageDisplaySize(const ImageRef& rImage) const;
    sal_Int32 ImageReserveFontHeightPt(const Size& rLogicalSize, bool bCaption) const;
    bool IsHorizontalRuleParagraph(sal_Int32 nPara) const;
    void ApplyStyleToParagraph(sal_Int32 nPara, ParagraphStyle eStyle);

    std::function<void()> m_aChangeHdl;
    std::function<void(bool)> m_aFindKeyHdl;
    std::function<OString(const OUString&)> m_aAssetProvider;
    std::function<void(const OUString&)> m_aLinkActivateHdl;
    std::function<void()> m_aScrollChangeHdl;
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
