/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guidedialogs.hxx"

#include "guideeditor.hxx"
#include "guideimport.hxx"
#include "guidepanel.hxx"
#include "guidetemplate.hxx"

#include <com/sun/star/ui/dialogs/ExecutableDialogResults.hpp>
#include <com/sun/star/ui/dialogs/FilePicker.hpp>
#include <com/sun/star/ui/dialogs/TemplateDescription.hpp>
#include <com/sun/star/ui/dialogs/XFilePicker3.hpp>
#include <comphelper/processfactory.hxx>
#include <osl/file.hxx>
#include <rtl/ustrbuf.hxx>
#include <vcl/ColorDialog.hxx>
#include <vcl/svapp.hxx>
#include <vcl/vclenum.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Button.hxx>
#include <vcl/weld/CheckButton.hxx>
#include <vcl/weld/ComboBox.hxx>
#include <vcl/weld/Dialog.hxx>
#include <vcl/weld/Entry.hxx>
#include <vcl/weld/Label.hxx>
#include <vcl/weld/SpinButton.hxx>
#include <vcl/weld/TextView.hxx>
#include <vcl/weld/TreeView.hxx>
#include <vcl/weld/Window.hxx>

#include <algorithm>
#include <memory>
#include <optional>
#include <set>

namespace guide
{
namespace
{
OUString ColorLabel(const Color& rColor)
{
    if (rColor == COL_AUTO)
        return u"Automatic"_ustr;
    static const char aDigits[] = "0123456789ABCDEF";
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

class CharacterDialog
{
public:
    CharacterDialog(weld::Window* pParent, GuideEditView& rEditor)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/characterdialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"CharacterDialog"_ustr))
        , m_xFontFamily(m_xBuilder->weld_combo_box(u"fontfamily"_ustr))
        , m_xFontSize(m_xBuilder->weld_spin_button(u"fontsize"_ustr))
        , m_xBold(m_xBuilder->weld_check_button(u"bold"_ustr))
        , m_xItalic(m_xBuilder->weld_check_button(u"italic"_ustr))
        , m_xUnderline(m_xBuilder->weld_check_button(u"underline"_ustr))
        , m_xStrikeout(m_xBuilder->weld_check_button(u"strikeout"_ustr))
        , m_xPosition(m_xBuilder->weld_combo_box(u"position"_ustr))
        , m_xTextColorButton(m_xBuilder->weld_button(u"textcolor"_ustr))
        , m_xTextColorValue(m_xBuilder->weld_label(u"textcolorvalue"_ustr))
        , m_xTextDefault(m_xBuilder->weld_button(u"textdefault"_ustr))
        , m_xBgColorButton(m_xBuilder->weld_button(u"bgcolor"_ustr))
        , m_xBgColorValue(m_xBuilder->weld_label(u"bgcolorvalue"_ustr))
        , m_xBgDefault(m_xBuilder->weld_button(u"bgdefault"_ustr))
    {
        const CharacterFormat aFormat = rEditor.CurrentCharacterFormat();
        static const char* const aFonts[] = {
            "Liberation Sans", "Liberation Serif", "Liberation Mono",
            "DejaVu Sans",     "DejaVu Serif",     "DejaVu Sans Mono",
            "Noto Sans",       "Noto Serif",       "FreeSans",
            "FreeSerif",       "FreeMono",         "Arial",
            "Times New Roman", "Courier New",
        };
        for (const char* pFont : aFonts)
            m_xFontFamily->append_text(OUString::createFromAscii(pFont));
        if (!aFormat.sFontFamily.isEmpty()
            && m_xFontFamily->find_text(aFormat.sFontFamily) < 0)
            m_xFontFamily->append_text(aFormat.sFontFamily);
        m_xFontFamily->set_entry_text(aFormat.sFontFamily);
        m_xFontSize->set_digits(0);
        m_xFontSize->set_range(4, 144);
        m_xFontSize->set_value(std::clamp<sal_Int32>(aFormat.nFontSizePt, 4, 144));
        m_xBold->set_active(aFormat.bBold);
        m_xItalic->set_active(aFormat.bItalic);
        m_xUnderline->set_active(aFormat.bUnderline);
        m_xStrikeout->set_active(aFormat.bStrikeout);
        m_xPosition->append_text(u"Normal"_ustr);
        m_xPosition->append_text(u"Superscript"_ustr);
        m_xPosition->append_text(u"Subscript"_ustr);
        m_xPosition->set_active(std::clamp(aFormat.nEscapement, 0, 2));
        m_aTextColor = aFormat.nTextColor;
        m_aBackgroundColor = aFormat.nBackgroundColor;
        UpdateColorLabels();
        m_xTextColorButton->connect_clicked(LINK(this, CharacterDialog, TextColorHdl));
        m_xTextDefault->connect_clicked(LINK(this, CharacterDialog, TextDefaultHdl));
        m_xBgColorButton->connect_clicked(LINK(this, CharacterDialog, BgColorHdl));
        m_xBgDefault->connect_clicked(LINK(this, CharacterDialog, BgDefaultHdl));
    }

    int Run() { return m_xDialog->run(); }

    CharacterFormat GetFormat() const
    {
        CharacterFormat aFormat;
        aFormat.sFontFamily = m_xFontFamily->get_active_text().trim();
        aFormat.nFontSizePt = static_cast<sal_Int32>(m_xFontSize->get_value());
        aFormat.bBold = m_xBold->get_active();
        aFormat.bItalic = m_xItalic->get_active();
        aFormat.bUnderline = m_xUnderline->get_active();
        aFormat.bStrikeout = m_xStrikeout->get_active();
        aFormat.nEscapement = std::clamp(m_xPosition->get_active(), 0, 2);
        aFormat.nTextColor = m_aTextColor;
        aFormat.nBackgroundColor = m_aBackgroundColor;
        return aFormat;
    }

private:
    void UpdateColorLabels()
    {
        m_xTextColorValue->set_label(ColorLabel(m_aTextColor));
        m_xBgColorValue->set_label(m_aBackgroundColor == COL_AUTO ? u"None"_ustr
                                                                  : ColorLabel(m_aBackgroundColor));
    }

    DECL_LINK(TextColorHdl, weld::Button&, void);
    DECL_LINK(TextDefaultHdl, weld::Button&, void);
    DECL_LINK(BgColorHdl, weld::Button&, void);
    DECL_LINK(BgDefaultHdl, weld::Button&, void);

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::ComboBox> m_xFontFamily;
    std::unique_ptr<weld::SpinButton> m_xFontSize;
    std::unique_ptr<weld::CheckButton> m_xBold;
    std::unique_ptr<weld::CheckButton> m_xItalic;
    std::unique_ptr<weld::CheckButton> m_xUnderline;
    std::unique_ptr<weld::CheckButton> m_xStrikeout;
    std::unique_ptr<weld::ComboBox> m_xPosition;
    std::unique_ptr<weld::Button> m_xTextColorButton;
    std::unique_ptr<weld::Label> m_xTextColorValue;
    std::unique_ptr<weld::Button> m_xTextDefault;
    std::unique_ptr<weld::Button> m_xBgColorButton;
    std::unique_ptr<weld::Label> m_xBgColorValue;
    std::unique_ptr<weld::Button> m_xBgDefault;
    Color m_aTextColor = COL_AUTO;
    Color m_aBackgroundColor = COL_AUTO;
};

IMPL_LINK(CharacterDialog, TextColorHdl, weld::Button&, rButton, void)
{
    (void)rButton;
    ColorDialog aDialog(m_xDialog.get());
    aDialog.SetColor(m_aTextColor == COL_AUTO ? Color(COL_BLACK) : m_aTextColor);
    if (aDialog.Execute() == RET_OK)
    {
        m_aTextColor = aDialog.GetColor();
        UpdateColorLabels();
    }
}

IMPL_LINK(CharacterDialog, TextDefaultHdl, weld::Button&, rButton, void)
{
    (void)rButton;
    m_aTextColor = COL_AUTO;
    UpdateColorLabels();
}

IMPL_LINK(CharacterDialog, BgColorHdl, weld::Button&, rButton, void)
{
    (void)rButton;
    ColorDialog aDialog(m_xDialog.get());
    aDialog.SetColor(m_aBackgroundColor == COL_AUTO ? Color(COL_WHITE) : m_aBackgroundColor);
    if (aDialog.Execute() == RET_OK)
    {
        m_aBackgroundColor = aDialog.GetColor();
        UpdateColorLabels();
    }
}

IMPL_LINK(CharacterDialog, BgDefaultHdl, weld::Button&, rButton, void)
{
    (void)rButton;
    m_aBackgroundColor = COL_AUTO;
    UpdateColorLabels();
}

class ParagraphDialog
{
public:
    ParagraphDialog(weld::Window* pParent, GuideEditView& rEditor)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/paragraphdialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"ParagraphDialog"_ustr))
        , m_xAlign(m_xBuilder->weld_combo_box(u"align"_ustr))
        , m_xLeft(m_xBuilder->weld_spin_button(u"leftindent"_ustr))
        , m_xRight(m_xBuilder->weld_spin_button(u"rightindent"_ustr))
        , m_xFirstLine(m_xBuilder->weld_spin_button(u"firstline"_ustr))
        , m_xAbove(m_xBuilder->weld_spin_button(u"above"_ustr))
        , m_xBelow(m_xBuilder->weld_spin_button(u"below"_ustr))
        , m_xLineSpacing(m_xBuilder->weld_spin_button(u"linespacing"_ustr))
    {
        const ParagraphFormat aFormat = rEditor.CurrentParagraphFormat();
        m_xAlign->append_text(u"Left"_ustr);
        m_xAlign->append_text(u"Center"_ustr);
        m_xAlign->append_text(u"Right"_ustr);
        m_xAlign->append_text(u"Justified"_ustr);
        m_xAlign->set_active(std::clamp(aFormat.nAlign, 0, 3));
        ConfigureSpin(*m_xLeft, 0, 500, std::clamp(aFormat.nLeftIndentPt, 0, 500));
        ConfigureSpin(*m_xRight, 0, 500, std::clamp(aFormat.nRightIndentPt, 0, 500));
        ConfigureSpin(*m_xFirstLine, -200, 500, std::clamp(aFormat.nFirstLineIndentPt, -200, 500));
        ConfigureSpin(*m_xAbove, 0, 200, std::clamp(aFormat.nSpaceAbovePt, 0, 200));
        ConfigureSpin(*m_xBelow, 0, 200, std::clamp(aFormat.nSpaceBelowPt, 0, 200));
        ConfigureSpin(*m_xLineSpacing, 50, 300, std::clamp(aFormat.nLineSpacingPct, 50, 300));
    }

    int Run() { return m_xDialog->run(); }

    ParagraphFormat GetFormat() const
    {
        ParagraphFormat aFormat;
        aFormat.nAlign = std::clamp(m_xAlign->get_active(), 0, 3);
        aFormat.nLeftIndentPt = static_cast<int>(m_xLeft->get_value());
        aFormat.nRightIndentPt = static_cast<int>(m_xRight->get_value());
        aFormat.nFirstLineIndentPt = static_cast<int>(m_xFirstLine->get_value());
        aFormat.nSpaceAbovePt = static_cast<int>(m_xAbove->get_value());
        aFormat.nSpaceBelowPt = static_cast<int>(m_xBelow->get_value());
        aFormat.nLineSpacingPct = static_cast<int>(m_xLineSpacing->get_value());
        return aFormat;
    }

private:
    static void ConfigureSpin(weld::SpinButton& rSpin, sal_Int64 nMin, sal_Int64 nMax,
                              sal_Int64 nValue)
    {
        rSpin.set_digits(0);
        rSpin.set_range(nMin, nMax);
        rSpin.set_value(nValue);
    }

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::ComboBox> m_xAlign;
    std::unique_ptr<weld::SpinButton> m_xLeft;
    std::unique_ptr<weld::SpinButton> m_xRight;
    std::unique_ptr<weld::SpinButton> m_xFirstLine;
    std::unique_ptr<weld::SpinButton> m_xAbove;
    std::unique_ptr<weld::SpinButton> m_xBelow;
    std::unique_ptr<weld::SpinButton> m_xLineSpacing;
};

class FindDialog
{
public:
    FindDialog(weld::Window* pParent, GuidePanel& rPanel, bool bReplace)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/finddialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"FindDialog"_ustr))
        , m_xFindWhat(m_xBuilder->weld_combo_box(u"findwhat"_ustr))
        , m_xReplaceWith(m_xBuilder->weld_combo_box(u"replacewith"_ustr))
        , m_xMatchCase(m_xBuilder->weld_check_button(u"matchcase"_ustr))
        , m_xWholeWord(m_xBuilder->weld_check_button(u"wholeword"_ustr))
        , m_xFindNext(m_xBuilder->weld_button(u"findnext"_ustr))
        , m_xFindPrevious(m_xBuilder->weld_button(u"findprevious"_ustr))
        , m_xReplaceOne(m_xBuilder->weld_button(u"replaceone"_ustr))
        , m_xReplaceAll(m_xBuilder->weld_button(u"replaceall"_ustr))
        , m_xClose(m_xBuilder->weld_button(u"close"_ustr))
        , m_xStatus(m_xBuilder->weld_label(u"status"_ustr))
        , m_rPanel(rPanel)
    {
        FindDialogState& rState = m_rPanel.FindState();
        const OUString aSelected = m_rPanel.SelectedText();
        if (!aSelected.isEmpty() && aSelected.indexOf(u'\n') < 0
            && aSelected.indexOf(u'\r') < 0)
            rState.aFindWhat = aSelected;
        m_xFindWhat->set_entry_text(rState.aFindWhat);
        m_xReplaceWith->set_entry_text(rState.aReplaceWith);
        m_xMatchCase->set_active(rState.bMatchCase);
        m_xWholeWord->set_active(rState.bWholeWords);
        m_xFindNext->connect_clicked(LINK(this, FindDialog, ButtonHdl));
        m_xFindPrevious->connect_clicked(LINK(this, FindDialog, ButtonHdl));
        m_xReplaceOne->connect_clicked(LINK(this, FindDialog, ButtonHdl));
        m_xReplaceAll->connect_clicked(LINK(this, FindDialog, ButtonHdl));
        m_xClose->connect_clicked(LINK(this, FindDialog, ButtonHdl));
        m_xFindWhat->connect_entry_activate(LINK(this, FindDialog, FindActivateHdl));
        m_xReplaceWith->connect_entry_activate(LINK(this, FindDialog, ReplaceActivateHdl));
        if (bReplace && !rState.aFindWhat.isEmpty())
            m_xReplaceWith->grab_focus();
        else
        {
            m_xFindWhat->grab_focus();
            m_xFindWhat->select_entry_region(0, -1);
        }
    }

    int Run()
    {
        const int nRet = m_xDialog->run();
        SyncState();
        return nRet;
    }

private:
    void SyncState()
    {
        FindDialogState& rState = m_rPanel.FindState();
        rState.aFindWhat = m_xFindWhat->get_active_text();
        rState.aReplaceWith = m_xReplaceWith->get_active_text();
        rState.bMatchCase = m_xMatchCase->get_active();
        rState.bWholeWords = m_xWholeWord->get_active();
    }

    FindOptions Options() const
    {
        FindOptions aOptions;
        aOptions.bMatchCase = m_xMatchCase->get_active();
        aOptions.bWholeWords = m_xWholeWord->get_active();
        return aOptions;
    }

    void Say(const OUString& rText) { m_xStatus->set_label(rText); }

    void Find(bool bBackward)
    {
        SyncState();
        if (m_rPanel.FindState().aFindWhat.isEmpty())
        {
            Say(u"Type what to find."_ustr);
            return;
        }
        if (m_rPanel.FindNext(bBackward))
            Say(OUString());
        else
            Say(u"No matches found."_ustr);
    }

    void ReplaceOne()
    {
        SyncState();
        FindDialogState& rState = m_rPanel.FindState();
        if (rState.aFindWhat.isEmpty())
        {
            Say(u"Type what to find."_ustr);
            return;
        }
        GuideEditView& rEditor = m_rPanel.Editor();
        const FindOptions aOptions = Options();
        if (rEditor.SelectionMatches(rState.aFindWhat, aOptions))
        {
            rEditor.ReplaceSelection(rState.aReplaceWith);
            m_rPanel.FindNext(false);
            Say(u"Replaced 1 occurrence."_ustr);
        }
        else if (m_rPanel.FindNext(false))
            Say(u"Found the next match. Press Replace again to replace it."_ustr);
        else
            Say(u"No matches found."_ustr);
    }

    void ReplaceEverywhere()
    {
        SyncState();
        FindDialogState& rState = m_rPanel.FindState();
        if (rState.aFindWhat.isEmpty())
        {
            Say(u"Type what to find."_ustr);
            return;
        }
        const int nCount = m_rPanel.Editor().ReplaceAll(rState.aFindWhat, rState.aReplaceWith,
                                                       Options());
        if (nCount == 0)
            Say(u"No matches found."_ustr);
        else if (nCount == 1)
            Say(u"Replaced 1 occurrence."_ustr);
        else
            Say(u"Replaced "_ustr + OUString::number(nCount) + u" occurrences."_ustr);
    }

    DECL_LINK(ButtonHdl, weld::Button&, void);
    DECL_LINK(FindActivateHdl, weld::ComboBox&, bool);
    DECL_LINK(ReplaceActivateHdl, weld::ComboBox&, bool);

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::ComboBox> m_xFindWhat;
    std::unique_ptr<weld::ComboBox> m_xReplaceWith;
    std::unique_ptr<weld::CheckButton> m_xMatchCase;
    std::unique_ptr<weld::CheckButton> m_xWholeWord;
    std::unique_ptr<weld::Button> m_xFindNext;
    std::unique_ptr<weld::Button> m_xFindPrevious;
    std::unique_ptr<weld::Button> m_xReplaceOne;
    std::unique_ptr<weld::Button> m_xReplaceAll;
    std::unique_ptr<weld::Button> m_xClose;
    std::unique_ptr<weld::Label> m_xStatus;
    GuidePanel& m_rPanel;
};

IMPL_LINK(FindDialog, ButtonHdl, weld::Button&, rButton, void)
{
    if (&rButton == m_xFindNext.get())
        Find(false);
    else if (&rButton == m_xFindPrevious.get())
        Find(true);
    else if (&rButton == m_xReplaceOne.get())
        ReplaceOne();
    else if (&rButton == m_xReplaceAll.get())
        ReplaceEverywhere();
    else if (&rButton == m_xClose.get())
        m_xDialog->response(RET_CANCEL);
}

IMPL_LINK_NOARG(FindDialog, FindActivateHdl, weld::ComboBox&, bool)
{
    Find(false);
    return true;
}

IMPL_LINK_NOARG(FindDialog, ReplaceActivateHdl, weld::ComboBox&, bool)
{
    ReplaceOne();
    return true;
}

class LinkDialog
{
public:
    LinkDialog(weld::Window* pParent, GuidePanel& rPanel)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/linkdialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"LinkDialog"_ustr))
        , m_xText(m_xBuilder->weld_entry(u"linktext"_ustr))
        , m_xTarget(m_xBuilder->weld_entry(u"linktarget"_ustr))
        , m_xTopics(m_xBuilder->weld_combo_box(u"topictarget"_ustr))
        , m_xStatus(m_xBuilder->weld_label(u"status"_ustr))
    {
        m_xTopics->append_text(u"(choose a topic)"_ustr);
        mAIds.emplace_back();
        for (const auto& [rId, rTitle] : rPanel.TopicChoices())
        {
            m_xTopics->append_text(rTitle);
            mAIds.push_back(rId);
        }
        m_xTopics->set_active(0);
        const OUString aSelected = rPanel.SelectedText();
        if (!aSelected.isEmpty() && aSelected.indexOf(u'\n') < 0
            && aSelected.indexOf(u'\r') < 0)
        {
            m_xText->set_text(aSelected);
            m_xTarget->grab_focus();
        }
        else
        {
            m_xText->grab_focus();
        }
        m_xTopics->connect_changed(LINK(this, LinkDialog, TopicChangedHdl));
    }

    int Run() { return m_xDialog->run(); }
    OUString GetText() const { return m_xText->get_text().trim(); }
    OUString GetTarget() const { return m_xTarget->get_text().trim(); }

private:
    DECL_LINK(TopicChangedHdl, weld::ComboBox&, void);

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::Entry> m_xText;
    std::unique_ptr<weld::Entry> m_xTarget;
    std::unique_ptr<weld::ComboBox> m_xTopics;
    std::unique_ptr<weld::Label> m_xStatus;
    std::vector<OUString> mAIds;
};

IMPL_LINK_NOARG(LinkDialog, TopicChangedHdl, weld::ComboBox&, void)
{
    const int nActive = m_xTopics->get_active();
    if (nActive > 0 && nActive < static_cast<int>(mAIds.size()) && !mAIds[nActive].isEmpty())
        m_xTarget->set_text(u"topic:"_ustr + mAIds[nActive]);
}

class AnchorDialog
{
public:
    AnchorDialog(weld::Window* pParent, GuidePanel& rPanel)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/anchordialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"AnchorDialog"_ustr))
        , m_xName(m_xBuilder->weld_entry(u"anchorname"_ustr))
        , m_rPanel(rPanel)
    {
        m_xName->grab_focus();
    }

    int Run() { return m_xDialog->run(); }
    OUString GetName() const { return m_xName->get_text().trim(); }

private:
    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::Entry> m_xName;
    GuidePanel& m_rPanel;
};

class SnippetDialog
{
public:
    SnippetDialog(weld::Window* pParent, GuidePanel& rPanel)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/snippetdialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"SnippetDialog"_ustr))
        , m_xTree(m_xBuilder->weld_tree_view(u"snippetlist"_ustr))
        , m_xTitle(m_xBuilder->weld_entry(u"snippettitle"_ustr))
        , m_xSave(m_xBuilder->weld_button(u"saveselection"_ustr))
        , m_xInsert(m_xBuilder->weld_button(u"insert"_ustr))
        , m_xDelete(m_xBuilder->weld_button(u"delete"_ustr))
        , m_xStatus(m_xBuilder->weld_label(u"status"_ustr))
        , m_rPanel(rPanel)
    {
        m_xTree->set_column_fixed_widths({ 400 });
        m_xSave->connect_clicked(LINK(this, SnippetDialog, ButtonHdl));
        m_xInsert->connect_clicked(LINK(this, SnippetDialog, ButtonHdl));
        m_xDelete->connect_clicked(LINK(this, SnippetDialog, ButtonHdl));
        Refresh();
    }

    int Run() { return m_xDialog->run(); }
    OUString SelectedId() const { return m_xTree ? m_xTree->get_selected_id() : OUString(); }

private:
    void Refresh()
    {
        m_xTree->freeze();
        m_xTree->clear();
        m_xFirstIter.reset();
        for (const auto& [rId, rTitle] : m_rPanel.SnippetChoices())
        {
            auto xIter = m_xTree->make_iterator();
            m_xTree->insert(nullptr, -1, &rTitle, &rId, nullptr, nullptr, false, xIter.get());
            if (!m_xFirstIter)
                m_xFirstIter = std::move(xIter);
        }
        m_xTree->thaw();
        if (m_xFirstIter)
            m_xTree->select(*m_xFirstIter);
    }

    DECL_LINK(ButtonHdl, weld::Button&, void);

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::TreeView> m_xTree;
    std::unique_ptr<weld::Entry> m_xTitle;
    std::unique_ptr<weld::Button> m_xSave;
    std::unique_ptr<weld::Button> m_xInsert;
    std::unique_ptr<weld::Button> m_xDelete;
    std::unique_ptr<weld::Label> m_xStatus;
    std::unique_ptr<weld::TreeIter> m_xFirstIter;
    GuidePanel& m_rPanel;
};

IMPL_LINK(SnippetDialog, ButtonHdl, weld::Button&, rButton, void)
{
    if (&rButton == m_xInsert.get())
    {
        const OUString aId = SelectedId();
        if (aId.isEmpty())
        {
            m_xStatus->set_label(u"Choose a snippet first."_ustr);
            return;
        }
        m_xDialog->response(RET_OK);
        return;
    }
    if (&rButton == m_xDelete.get())
    {
        const OUString aId = SelectedId();
        if (aId.isEmpty())
        {
            m_xStatus->set_label(u"Choose a snippet first."_ustr);
            return;
        }
        m_rPanel.DeleteSnippet(aId);
        Refresh();
        m_xStatus->set_label(u"Snippet deleted."_ustr);
        return;
    }
    const OUString aContent = m_rPanel.SelectedText();
    if (aContent.isEmpty())
    {
        m_xStatus->set_label(u"Select the text in the document first."_ustr);
        return;
    }
    OUString aTitle = m_xTitle->get_text().trim();
    if (aTitle.isEmpty())
    {
        const OUString aTrimmed = aContent.trim();
        const sal_Int32 nLine = aTrimmed.indexOf(u'\n');
        aTitle = nLine >= 0 ? aTrimmed.copy(0, nLine).trim() : aTrimmed;
        if (aTitle.getLength() > 40)
            aTitle = aTitle.copy(0, 40).trim();
        if (aTitle.isEmpty())
            aTitle = u"Snippet"_ustr;
    }
    m_rPanel.SaveSnippet(aTitle, aContent);
    m_xTitle->set_text(OUString());
    Refresh();
    m_xStatus->set_label(u"Snippet saved."_ustr);
}

class ImageDialog
{
public:
    ImageDialog(weld::Window* pParent)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/imagedialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"ImageDialog"_ustr))
        , m_xFile(m_xBuilder->weld_entry(u"imagefile"_ustr))
        , m_xBrowse(m_xBuilder->weld_button(u"browse"_ustr))
        , m_xCaption(m_xBuilder->weld_entry(u"imagecaption"_ustr))
        , m_xWidth(m_xBuilder->weld_spin_button(u"imagewidth"_ustr))
    {
        m_xWidth->set_digits(0);
        m_xWidth->set_range(0, 4096);
        m_xWidth->set_value(0);
        m_xBrowse->connect_clicked(LINK(this, ImageDialog, BrowseHdl));
        m_xFile->grab_focus();
    }

    int Run() { return m_xDialog->run(); }
    OUString GetFile() const { return m_xFile->get_text().trim(); }
    OUString GetCaption() const { return m_xCaption->get_text().trim(); }
    sal_Int32 GetWidth() const { return static_cast<sal_Int32>(m_xWidth->get_value()); }

private:
    DECL_LINK(BrowseHdl, weld::Button&, void);

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::Entry> m_xFile;
    std::unique_ptr<weld::Button> m_xBrowse;
    std::unique_ptr<weld::Entry> m_xCaption;
    std::unique_ptr<weld::SpinButton> m_xWidth;
};

IMPL_LINK_NOARG(ImageDialog, BrowseHdl, weld::Button&, void)
{
    try
    {
        auto xPicker = com::sun::star::ui::dialogs::FilePicker::createWithMode(
            comphelper::getProcessComponentContext(),
            com::sun::star::ui::dialogs::TemplateDescription::FILEOPEN_SIMPLE);
        xPicker->setTitle(u"Choose Image"_ustr);
        xPicker->appendFilter(u"Images"_ustr,
                              u"*.png;*.jpg;*.jpeg;*.gif;*.bmp;*.svg;*.webp"_ustr);
        xPicker->appendFilter(u"All files"_ustr, u"*"_ustr);
        if (xPicker->execute() == com::sun::star::ui::dialogs::ExecutableDialogResults::OK)
        {
            const auto aFiles = xPicker->getSelectedFiles();
            if (aFiles.hasElements())
                m_xFile->set_text(aFiles[0]);
        }
    }
    catch (const com::sun::star::uno::Exception&)
    {
    }
}
}

void RunCharacterDialog(weld::Window* pParent, GuidePanel& rPanel)
{
    std::optional<CharacterFormat> aFormat;
    {
        CharacterDialog aDialog(pParent, rPanel.Editor());
        if (aDialog.Run() == RET_OK)
        {
            aFormat = aDialog.GetFormat();
        }
    }
    if (aFormat)
        rPanel.Editor().ApplyCharacterFormat(*aFormat);
    rPanel.FocusEditor();
}

void RunParagraphDialog(weld::Window* pParent, GuidePanel& rPanel)
{
    std::optional<ParagraphFormat> aFormat;
    {
        ParagraphDialog aDialog(pParent, rPanel.Editor());
        if (aDialog.Run() == RET_OK)
            aFormat = aDialog.GetFormat();
    }
    if (aFormat)
        rPanel.Editor().ApplyParagraphFormat(*aFormat);
    rPanel.FocusEditor();
}

void RunFindDialog(weld::Window* pParent, GuidePanel& rPanel, bool bReplace)
{
    {
        FindDialog aDialog(pParent, rPanel, bReplace);
        aDialog.Run();
    }
    rPanel.FocusEditor();
}

void RunLinkDialog(weld::Window* pParent, GuidePanel& rPanel)
{
    OUString aText;
    OUString aTarget;
    bool bAccepted = false;
    {
        LinkDialog aDialog(pParent, rPanel);
        if (aDialog.Run() == RET_OK)
        {
            bAccepted = true;
            aText = aDialog.GetText();
            aTarget = aDialog.GetTarget();
        }
    }
    if (bAccepted)
    {
        if (!aTarget.isEmpty())
            rPanel.InsertLink(aText, aTarget);
        else
            rPanel.ShowMessage(u"Link target is empty"_ustr);
    }
    rPanel.FocusEditor();
}

void RunAnchorDialog(weld::Window* pParent, GuidePanel& rPanel)
{
    OUString aName;
    {
        AnchorDialog aDialog(pParent, rPanel);
        if (aDialog.Run() == RET_OK)
            aName = aDialog.GetName();
    }
    if (!aName.isEmpty())
        rPanel.InsertAnchor(aName);
    rPanel.FocusEditor();
}

void RunSnippetsDialog(weld::Window* pParent, GuidePanel& rPanel)
{
    OUString aId;
    {
        SnippetDialog aDialog(pParent, rPanel);
        if (aDialog.Run() == RET_OK)
            aId = aDialog.SelectedId();
    }
    if (!aId.isEmpty())
        rPanel.InsertSnippet(aId);
    rPanel.FocusEditor();
}

void RunImageDialog(weld::Window* pParent, GuidePanel& rPanel)
{
    OUString aFile;
    OUString aCaption;
    sal_Int32 nWidth = 0;
    {
        ImageDialog aDialog(pParent);
        if (aDialog.Run() == RET_OK)
        {
            aFile = aDialog.GetFile();
            aCaption = aDialog.GetCaption();
            nWidth = aDialog.GetWidth();
        }
    }
    if (!aFile.isEmpty())
    {
        OUString aError;
        if (!rPanel.InsertImageFile(aFile, aCaption, nWidth, aError))
            rPanel.ShowMessage(aError);
    }
    rPanel.FocusEditor();
}

class TopicPropertiesDialog
{
public:
    TopicPropertiesDialog(weld::Window* pParent, GuidePanel& rPanel)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/topicpropertiesdialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"TopicPropertiesDialog"_ustr))
        , m_xId(m_xBuilder->weld_entry(u"topic_id"_ustr))
        , m_xTitle(m_xBuilder->weld_entry(u"topic_title"_ustr))
        , m_xKeywords(m_xBuilder->weld_entry(u"topic_keywords"_ustr))
        , m_xStatus(m_xBuilder->weld_combo_box(u"topic_status"_ustr))
        , m_xExcluded(m_xBuilder->weld_check_button(u"topic_excluded"_ustr))
        , m_xDescription(m_xBuilder->weld_text_view(u"topic_description"_ustr))
    {
        m_xStatus->append_text(u"Draft"_ustr);
        m_xStatus->append_text(u"Done"_ustr);
        m_xStatus->set_active(0);
        if (const GuideTopic* pTopic = rPanel.CurrentTopic())
        {
            m_xId->set_text(pTopic->aId);
            m_xTitle->set_text(pTopic->aTitle);
            m_xKeywords->set_text(pTopic->aKeywords);
            m_xDescription->set_text(pTopic->aDescription);
            m_xStatus->set_active(pTopic->eStatus == TopicStatus::Done ? 1 : 0);
            m_xExcluded->set_active(pTopic->bExcluded);
        }
        m_xTitle->grab_focus();
        m_xTitle->select_region(0, -1);
    }

    int Run() { return m_xDialog->run(); }

    TopicProperties GetProperties() const
    {
        TopicProperties aProps;
        aProps.aId = m_xId->get_text().trim();
        aProps.aTitle = m_xTitle->get_text().trim();
        aProps.aKeywords = m_xKeywords->get_text().trim();
        aProps.aDescription = m_xDescription->get_text().trim();
        aProps.eStatus = m_xStatus->get_active() == 1 ? TopicStatus::Done : TopicStatus::Draft;
        aProps.bExcluded = m_xExcluded->get_active();
        return aProps;
    }

private:
    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::Entry> m_xId;
    std::unique_ptr<weld::Entry> m_xTitle;
    std::unique_ptr<weld::Entry> m_xKeywords;
    std::unique_ptr<weld::ComboBox> m_xStatus;
    std::unique_ptr<weld::CheckButton> m_xExcluded;
    std::unique_ptr<weld::TextView> m_xDescription;
};

class ProjectSettingsDialog
{
public:
    ProjectSettingsDialog(weld::Window* pParent, GuidePanel& rPanel)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/projectsettingsdialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"ProjectSettingsDialog"_ustr))
        , m_xTitle(m_xBuilder->weld_entry(u"project_title"_ustr))
        , m_xVersion(m_xBuilder->weld_entry(u"project_version"_ustr))
        , m_xAuthor(m_xBuilder->weld_entry(u"project_author"_ustr))
        , m_xLanguage(m_xBuilder->weld_entry(u"project_language"_ustr))
        , m_xStartTopic(m_xBuilder->weld_combo_box(u"project_start_topic"_ustr))
        , m_xTemplate(m_xBuilder->weld_combo_box(u"project_template"_ustr))
        , m_xCustomCss(m_xBuilder->weld_entry(u"project_custom_css"_ustr))
        , m_xBrowseCss(m_xBuilder->weld_button(u"project_custom_css_browse"_ustr))
    {
        const GuideProjectSettings& rSettings = rPanel.ProjectSettings();
        m_xCustomCss->set_placeholder_text(u"assets/style.css"_ustr);
        m_xBrowseCss->connect_clicked(LINK(this, ProjectSettingsDialog, BrowseCssHdl));
        m_xTitle->set_text(rSettings.aTitle);
        m_xTitle->set_placeholder_text(rPanel.ProjectName());
        m_xVersion->set_text(rSettings.aVersion);
        m_xAuthor->set_text(rSettings.aAuthor);
        m_xLanguage->set_text(rSettings.aLanguage);
        m_xStartTopic->append(OUString(), u"(First included topic)"_ustr);
        for (const auto& [rId, rPath] : rPanel.TopicPathChoices())
            m_xStartTopic->append(rId, rPath);
        if (!rSettings.aStartTopic.isEmpty())
            m_xStartTopic->set_active_id(rSettings.aStartTopic);
        else
            m_xStartTopic->set_active(0);
        m_xTemplate->append(u"classic"_ustr, u"Classic"_ustr);
        m_xTemplate->append(u"minimal"_ustr, u"Minimal"_ustr);
        m_xTemplate->append(u"dark"_ustr, u"Dark"_ustr);
        const int nTemplate = m_xTemplate->find_id(rSettings.aTemplate);
        m_xTemplate->set_active(nTemplate >= 0 ? nTemplate : 0);
        m_xCustomCss->set_text(rSettings.aCustomCss);
        m_xTitle->grab_focus();
    }

    int Run() { return m_xDialog->run(); }

    GuideProjectSettings GetSettings() const
    {
        GuideProjectSettings aSettings;
        aSettings.aTitle = m_xTitle->get_text().trim();
        aSettings.aVersion = m_xVersion->get_text().trim();
        aSettings.aAuthor = m_xAuthor->get_text().trim();
        aSettings.aLanguage = m_xLanguage->get_text().trim();
        aSettings.aStartTopic = m_xStartTopic->get_active_id();
        aSettings.aTemplate = m_xTemplate->get_active_id();
        if (aSettings.aTemplate.isEmpty())
            aSettings.aTemplate = u"classic"_ustr;
        aSettings.aCustomCss = m_xCustomCss->get_text().trim();
        return aSettings;
    }

private:
    DECL_LINK(BrowseCssHdl, weld::Button&, void);

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::Entry> m_xTitle;
    std::unique_ptr<weld::Entry> m_xVersion;
    std::unique_ptr<weld::Entry> m_xAuthor;
    std::unique_ptr<weld::Entry> m_xLanguage;
    std::unique_ptr<weld::ComboBox> m_xStartTopic;
    std::unique_ptr<weld::ComboBox> m_xTemplate;
    std::unique_ptr<weld::Entry> m_xCustomCss;
    std::unique_ptr<weld::Button> m_xBrowseCss;
};

IMPL_LINK_NOARG(ProjectSettingsDialog, BrowseCssHdl, weld::Button&, void)
{
    try
    {
        auto xPicker = com::sun::star::ui::dialogs::FilePicker::createWithMode(
            comphelper::getProcessComponentContext(),
            com::sun::star::ui::dialogs::TemplateDescription::FILEOPEN_SIMPLE);
        xPicker->setTitle(u"Choose CSS File"_ustr);
        xPicker->appendFilter(u"CSS files"_ustr, u"*.css"_ustr);
        xPicker->appendFilter(u"All files"_ustr, u"*"_ustr);
        if (xPicker->execute() == com::sun::star::ui::dialogs::ExecutableDialogResults::OK)
        {
            const auto aFiles = xPicker->getSelectedFiles();
            if (aFiles.hasElements())
                m_xCustomCss->set_text(aFiles[0]);
        }
    }
    catch (const com::sun::star::uno::Exception&)
    {
    }
}

class ExportDialog
{
public:
    ExportDialog(weld::Window* pParent, GuidePanel& rPanel)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/exportdialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"ExportDialog"_ustr))
        , m_xMode(m_xBuilder->weld_combo_box(u"export_mode"_ustr))
        , m_xTopics(m_xBuilder->weld_tree_view(u"export_topics"_ustr))
    {
        m_xMode->append(u"html-multi"_ustr, u"HTML site (multi-page)"_ustr);
        m_xMode->append(u"html-single"_ustr, u"HTML page (single page)"_ustr);
        m_xMode->append(u"pdf"_ustr, u"PDF"_ustr);
        m_xMode->append(u"odt"_ustr, u"ODT"_ustr);
        m_xMode->append(u"docx"_ustr, u"DOCX"_ustr);
        m_xMode->append(u"epub"_ustr, u"EPUB"_ustr);
        m_xMode->append(u"markdown"_ustr, u"Markdown"_ustr);
        m_xMode->append(u"qt-help"_ustr, u"Qt Help (.qch)"_ustr);
        m_xMode->set_active(0);
        m_xTopics->enable_toggle_buttons();
        const std::vector<OUString> aDefaultIds = rPanel.DefaultExportTopics();
        const std::set<OUString> aDefault(aDefaultIds.begin(), aDefaultIds.end());
        for (const auto& [rId, rPath] : rPanel.TopicPathChoices())
        {
            const GuideTopic* pTopic = rPanel.FindTopic(rId);
            if (!pTopic)
                continue;
            const bool bInclude = aDefault.count(rId) > 0;
            std::unique_ptr<weld::TreeIter> xIter = m_xTopics->make_iterator();
            const OUString aLabel = rPath;
            m_xTopics->insert(nullptr, -1, &aLabel, &rId, nullptr, nullptr, false, xIter.get());
            m_xTopics->set_toggle(*xIter, bInclude ? TRISTATE_TRUE : TRISTATE_FALSE, -1);
        }
    }

    int Run() { return m_xDialog->run(); }

    ExportOptions GetOptions()
    {
        ExportOptions aOptions;
        const OUString aFormat = m_xMode->get_active_id();
        if (aFormat == u"html-single"_ustr)
            aOptions.eFormat = ExportFormat::HtmlSingle;
        else if (aFormat == u"pdf"_ustr)
            aOptions.eFormat = ExportFormat::Pdf;
        else if (aFormat == u"odt"_ustr)
            aOptions.eFormat = ExportFormat::Odt;
        else if (aFormat == u"docx"_ustr)
            aOptions.eFormat = ExportFormat::Docx;
        else if (aFormat == u"epub"_ustr)
            aOptions.eFormat = ExportFormat::Epub;
        else if (aFormat == u"markdown"_ustr)
            aOptions.eFormat = ExportFormat::Markdown;
        else if (aFormat == u"qt-help"_ustr)
            aOptions.eFormat = ExportFormat::QtHelp;
        else
            aOptions.eFormat = ExportFormat::HtmlMulti;
        m_xTopics->all_foreach(
            [&](weld::TreeIter& rIter)
            {
                if (m_xTopics->get_toggle(rIter, -1) != TRISTATE_FALSE)
                {
                    const OUString aId = m_xTopics->get_id(rIter);
                    if (!aId.isEmpty())
                        aOptions.aIncluded.push_back(aId);
                }
                return false;
            });
        return aOptions;
    }

private:
    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::ComboBox> m_xMode;
    std::unique_ptr<weld::TreeView> m_xTopics;
};

class QuickOpenDialog
{
public:
    QuickOpenDialog(weld::Window* pParent, GuidePanel& rPanel)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/quickopendialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"QuickOpenDialog"_ustr))
        , m_xSearch(m_xBuilder->weld_entry(u"quick_search"_ustr))
        , m_xList(m_xBuilder->weld_tree_view(u"quick_list"_ustr))
        , m_xStatus(m_xBuilder->weld_label(u"quick_status"_ustr))
        , m_rPanel(rPanel)
    {
        m_xList->set_column_fixed_widths({ 400 });
        m_xSearch->connect_changed(LINK(this, QuickOpenDialog, SearchChangedHdl));
        m_xSearch->connect_activate(LINK(this, QuickOpenDialog, SearchActivateHdl));
        m_xList->connect_item_activated(LINK(this, QuickOpenDialog, ActivatedHdl));
        Refresh();
        m_xSearch->grab_focus();
    }

    int Run() { return m_xDialog->run(); }

    OUString SelectedId() const
    {
        return m_xList ? m_xList->get_selected_id() : OUString();
    }

private:
    void Refresh()
    {
        const OUString aFilter = m_xSearch->get_text().trim().toAsciiLowerCase();
        m_xList->freeze();
        m_xList->clear();
        std::unique_ptr<weld::TreeIter> xFirst;
        for (const auto& [rId, rPath] : m_rPanel.TopicPathChoices())
        {
            const GuideTopic* pTopic = m_rPanel.FindTopic(rId);
            const OUString aKeywords = pTopic ? pTopic->aKeywords.toAsciiLowerCase() : OUString();
            const OUString aLowerPath = rPath.toAsciiLowerCase();
            if (!aFilter.isEmpty() && aLowerPath.indexOf(aFilter) < 0
                && aKeywords.indexOf(aFilter) < 0)
                continue;
            OUString aLabel = rPath;
            if (pTopic && pTopic->bExcluded)
                aLabel += u" (excluded)"_ustr;
            std::unique_ptr<weld::TreeIter> xIter = m_xList->make_iterator();
            const OUString aId = rId;
            m_xList->insert(nullptr, -1, &aLabel, &aId, nullptr, nullptr, false, xIter.get());
            if (!xFirst)
                xFirst = std::move(xIter);
        }
        m_xList->thaw();
        if (xFirst)
        {
            m_xList->select(*xFirst);
            m_xList->scroll_to_row(*xFirst);
            m_xStatus->set_label(OUString());
        }
        else
            m_xStatus->set_label(u"No matching topics"_ustr);
    }

    DECL_LINK(SearchChangedHdl, weld::TextWidget&, void);
    DECL_LINK(SearchActivateHdl, weld::Entry&, bool);
    DECL_LINK(ActivatedHdl, const weld::TreeIter&, bool);

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::Entry> m_xSearch;
    std::unique_ptr<weld::TreeView> m_xList;
    std::unique_ptr<weld::Label> m_xStatus;
    GuidePanel& m_rPanel;
};

IMPL_LINK_NOARG(QuickOpenDialog, SearchChangedHdl, weld::TextWidget&, void)
{
    Refresh();
}

IMPL_LINK_NOARG(QuickOpenDialog, SearchActivateHdl, weld::Entry&, bool)
{
    if (!SelectedId().isEmpty())
        m_xDialog->response(RET_OK);
    return true;
}

IMPL_LINK_NOARG(QuickOpenDialog, ActivatedHdl, const weld::TreeIter&, bool)
{
    if (!SelectedId().isEmpty())
        m_xDialog->response(RET_OK);
    return true;
}

class TopicTemplateDialog
{
public:
    TopicTemplateDialog(weld::Window* pParent, GuidePanel& rPanel)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/topictemplatedialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"NewTopicTemplateDialog"_ustr))
        , m_xTemplate(m_xBuilder->weld_combo_box(u"template_choice"_ustr))
        , m_xTitle(m_xBuilder->weld_entry(u"template_title"_ustr))
        , m_xSubtopic(m_xBuilder->weld_check_button(u"template_subtopic"_ustr))
        , m_xPreview(m_xBuilder->weld_text_view(u"template_preview"_ustr))
        , m_rPanel(rPanel)
        , m_aTemplates(BuiltinTopicTemplates())
    {
        for (const TopicTemplate& rTemplate : m_aTemplates)
            m_xTemplate->append(rTemplate.aId, rTemplate.aName);
        m_xTemplate->connect_changed(LINK(this, TopicTemplateDialog, TemplateChangedHdl));
        m_xTitle->connect_changed(LINK(this, TopicTemplateDialog, TitleChangedHdl));
        m_xTemplate->set_active(0);
        ApplyTemplate(0, true);
        m_xTitle->grab_focus();
        m_xTitle->select_region(0, -1);
    }

    int Run() { return m_xDialog->run(); }

    const TopicTemplate* SelectedTemplate() const
    {
        const OUString aId = m_xTemplate->get_active_id();
        for (const TopicTemplate& rTemplate : m_aTemplates)
            if (rTemplate.aId == aId)
                return &rTemplate;
        return m_aTemplates.empty() ? nullptr : &m_aTemplates.front();
    }

    OUString GetTitle() const { return m_xTitle->get_text().trim(); }
    bool IsSubtopic() const { return m_xSubtopic->get_active(); }

private:
    void ApplyTemplate(int nIndex, bool bSetTitle)
    {
        if (nIndex < 0 || nIndex >= static_cast<int>(m_aTemplates.size()))
            return;
        if (bSetTitle)
        {
            m_bSyncingTitle = true;
            m_xTitle->set_text(m_aTemplates[nIndex].aTitle);
            m_bSyncingTitle = false;
        }
        UpdatePreview();
    }

    void UpdatePreview()
    {
        const TopicTemplate* pTemplate = SelectedTemplate();
        if (!pTemplate)
        {
            m_xPreview->set_text(OUString());
            return;
        }
        m_xPreview->set_text(
            m_rPanel.PreviewTemplateText(m_xTitle->get_text(), pTemplate->aContent));
    }

    DECL_LINK(TemplateChangedHdl, weld::ComboBox&, void);
    DECL_LINK(TitleChangedHdl, weld::TextWidget&, void);

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::ComboBox> m_xTemplate;
    std::unique_ptr<weld::Entry> m_xTitle;
    std::unique_ptr<weld::CheckButton> m_xSubtopic;
    std::unique_ptr<weld::TextView> m_xPreview;
    GuidePanel& m_rPanel;
    std::vector<TopicTemplate> m_aTemplates;
    bool m_bSyncingTitle = false;
};

IMPL_LINK_NOARG(TopicTemplateDialog, TemplateChangedHdl, weld::ComboBox&, void)
{
    const OUString aId = m_xTemplate->get_active_id();
    for (size_t i = 0; i < m_aTemplates.size(); ++i)
    {
        if (m_aTemplates[i].aId == aId)
        {
            ApplyTemplate(static_cast<int>(i), true);
            break;
        }
    }
}

IMPL_LINK_NOARG(TopicTemplateDialog, TitleChangedHdl, weld::TextWidget&, void)
{
    if (!m_bSyncingTitle)
        UpdatePreview();
}

class ImportDialog
{
public:
    ImportDialog(weld::Window* pParent)
        : m_xBuilder(Application::CreateBuilder(pParent, u"guide/ui/importdialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"ImportDialog"_ustr))
        , m_xFile(m_xBuilder->weld_entry(u"import_file"_ustr))
        , m_xBrowse(m_xBuilder->weld_button(u"import_browse"_ustr))
        , m_xLevel(m_xBuilder->weld_combo_box(u"import_level"_ustr))
        , m_xAction(m_xBuilder->weld_combo_box(u"import_action"_ustr))
    {
        m_xFile->set_placeholder_text(u"document.md, document.html or document.docx"_ustr);
        m_xBrowse->connect_clicked(LINK(this, ImportDialog, BrowseHdl));
        m_xLevel->append(u"0"_ustr, u"Automatically"_ustr);
        m_xLevel->append(u"1"_ustr, u"Heading 1 (#)"_ustr);
        m_xLevel->append(u"2"_ustr, u"Heading 2 (##)"_ustr);
        m_xLevel->append(u"3"_ustr, u"Heading 3 (###)"_ustr);
        m_xLevel->set_active(0);
        m_xAction->append(u"append"_ustr, u"Append to current project"_ustr);
        m_xAction->append(u"replace"_ustr, u"Replace all topics"_ustr);
        m_xAction->set_active(0);
        m_xFile->grab_focus();
    }

    int Run() { return m_xDialog->run(); }
    OUString GetFile() const { return m_xFile->get_text().trim(); }
    int GetSplitLevel() const { return m_xLevel->get_active_id().toInt32(); }
    bool IsReplace() const { return m_xAction->get_active_id() == u"replace"_ustr; }

private:
    DECL_LINK(BrowseHdl, weld::Button&, void);

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::Entry> m_xFile;
    std::unique_ptr<weld::Button> m_xBrowse;
    std::unique_ptr<weld::ComboBox> m_xLevel;
    std::unique_ptr<weld::ComboBox> m_xAction;
};

IMPL_LINK_NOARG(ImportDialog, BrowseHdl, weld::Button&, void)
{
    try
    {
        auto xPicker = com::sun::star::ui::dialogs::FilePicker::createWithMode(
            comphelper::getProcessComponentContext(),
            com::sun::star::ui::dialogs::TemplateDescription::FILEOPEN_SIMPLE);
        xPicker->setTitle(u"Import Document"_ustr);
        xPicker->appendFilter(u"Supported documents"_ustr,
                              u"*.md;*.markdown;*.txt;*.html;*.htm;*.xhtml;*.docx;*.odt"_ustr);
        xPicker->appendFilter(u"Markdown files"_ustr, u"*.md;*.markdown;*.txt"_ustr);
        xPicker->appendFilter(u"HTML files"_ustr, u"*.html;*.htm;*.xhtml"_ustr);
        xPicker->appendFilter(u"Word documents"_ustr, u"*.docx"_ustr);
        xPicker->appendFilter(u"ODF text documents"_ustr, u"*.odt"_ustr);
        xPicker->appendFilter(u"All files"_ustr, u"*"_ustr);
        if (xPicker->execute() == com::sun::star::ui::dialogs::ExecutableDialogResults::OK)
        {
            const auto aFiles = xPicker->getSelectedFiles();
            if (aFiles.hasElements())
                m_xFile->set_text(aFiles[0]);
        }
    }
    catch (const com::sun::star::uno::Exception&)
    {
    }
}

void RunTopicPropertiesDialog(weld::Window* pParent, GuidePanel& rPanel)
{
    const GuideTopic* pTopic = rPanel.CurrentTopic();
    if (!pTopic)
        return;
    const OUString aOldId = pTopic->aId;
    TopicProperties aProps;
    {
        TopicPropertiesDialog aDialog(pParent, rPanel);
        if (aDialog.Run() != RET_OK)
            return;
        aProps = aDialog.GetProperties();
    }
    OUString aError;
    if (!rPanel.ApplyTopicProperties(aOldId, aProps, aError))
        rPanel.ShowMessage(aError);
    else
        rPanel.FocusEditor();
}

void RunProjectSettingsDialog(weld::Window* pParent, GuidePanel& rPanel)
{
    ProjectSettingsDialog aDialog(pParent, rPanel);
    if (aDialog.Run() == RET_OK)
    {
        OUString aError;
        if (!rPanel.ApplyProjectSettings(aDialog.GetSettings(), aError))
            rPanel.ShowMessage(aError);
    }
}

void RunQuickOpenDialog(weld::Window* pParent, GuidePanel& rPanel)
{
    OUString aId;
    {
        QuickOpenDialog aDialog(pParent, rPanel);
        if (aDialog.Run() == RET_OK)
            aId = aDialog.SelectedId();
    }
    if (!aId.isEmpty())
    {
        rPanel.SelectTopic(aId);
        rPanel.FocusEditor();
    }
}

bool RunExportDialog(weld::Window* pParent, GuidePanel& rPanel, ExportOptions& rOptions)
{
    ExportDialog aDialog(pParent, rPanel);
    if (aDialog.Run() != RET_OK)
        return false;
    rOptions = aDialog.GetOptions();
    return true;
}
void RunNewTopicTemplateDialog(weld::Window* pParent, GuidePanel& rPanel)
{
    OUString aTitle;
    OUString aContent;
    bool bChild = false;
    {
        TopicTemplateDialog aDialog(pParent, rPanel);
        if (aDialog.Run() != RET_OK)
            return;
        aTitle = aDialog.GetTitle();
        bChild = aDialog.IsSubtopic();
        if (const TopicTemplate* pTemplate = aDialog.SelectedTemplate())
        {
            aContent = pTemplate->aContent;
            if (aTitle.isEmpty())
                aTitle = pTemplate->aTitle;
        }
    }
    rPanel.AddTopicFromTemplate(aTitle, aContent, bChild);
}

void RunImportDialog(weld::Window* pParent, GuidePanel& rPanel)
{
    OUString aFile;
    int nLevel = 0;
    bool bReplace = false;
    {
        ImportDialog aDialog(pParent);
        if (aDialog.Run() != RET_OK)
            return;
        aFile = aDialog.GetFile();
        nLevel = aDialog.GetSplitLevel();
        bReplace = aDialog.IsReplace();
    }
    if (aFile.isEmpty())
    {
        rPanel.ShowMessage(u"Choose a file to import"_ustr);
        return;
    }
    OUString aUrl = aFile;
    if (!aUrl.startsWith(u"file:"))
    {
        OUString aConverted;
        if (osl::FileBase::getFileURLFromSystemPath(aUrl, aConverted) == osl::FileBase::E_None)
            aUrl = aConverted;
    }
    std::vector<ImportedTopic> aTopics;
    std::vector<ImportedAsset> aAssets;
    OUString aError;
    if (!ImportTopicsFromFile(aUrl, nLevel, aTopics, aAssets, aError))
    {
        rPanel.ShowMessage(aError);
        return;
    }
    if (!rPanel.ImportTopics(aTopics, aAssets, bReplace, aError))
    {
        rPanel.ShowMessage(aError);
        return;
    }
    rPanel.ShowMessage(u"Imported topics: "_ustr + OUString::number(aTopics.size()));
    rPanel.FocusEditor();
}

}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
