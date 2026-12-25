/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "finddialog.hxx"

#include "editpanel.hxx"
#include "settings.hxx" // code/source: where the search history and options are kept

#include <vcl/svapp.hxx>
#include <vcl/vclenum.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Button.hxx>
#include <vcl/weld/CheckButton.hxx>
#include <vcl/weld/ComboBox.hxx>
#include <vcl/weld/Container.hxx>
#include <vcl/weld/Dialog.hxx>
#include <vcl/weld/Label.hxx>
#include <vcl/weld/Notebook.hxx>
#include <vcl/weld/RadioButton.hxx>
#include <vcl/weld/Widget.hxx>

#include <algorithm>
#include <memory>
#include <vector>

namespace scribe
{
namespace
{
using code::BehaviorSettings;
namespace Settings = code::Settings;

/// the most entries each history keeps
constexpr size_t MaxHistory = 20;

void Remember(std::vector<OUString>& rHistory, const OUString& rText)
{
    if (rText.isEmpty())
        return;
    rHistory.erase(std::remove(rHistory.begin(), rHistory.end(), rText), rHistory.end());
    rHistory.insert(rHistory.begin(), rText);
    if (rHistory.size() > MaxHistory)
        rHistory.resize(MaxHistory);
}

void FillHistory(weld::ComboBox& rCombo, const std::vector<OUString>& rHistory)
{
    rCombo.clear();
    for (const OUString& rText : rHistory)
        rCombo.append_text(rText);
}

/// What one tab holds; the two tabs are kept in step with each other whenever
/// the user moves from one to the other.
struct PageState
{
    OUString aFindWhat;
    OUString aReplaceWith;
    bool bMatchCase = false;
    bool bWholeWord = false;
    FindMode eMode = FindMode::Normal;
    bool bBackward = false;
    bool bWrapAround = true;
};

class FindPage
{
public:
    FindPage(weld::Container* pHost, bool bReplace)
        : m_xBuilder(Application::CreateBuilder(pHost, u"scribe/ui/findpage.ui"_ustr))
        , m_xRoot(m_xBuilder->weld_container(u"FindPage"_ustr))
        , m_xFindWhat(m_xBuilder->weld_combo_box(u"findwhat"_ustr))
        , m_xReplaceLabel(m_xBuilder->weld_label(u"replacelabel"_ustr))
        , m_xReplaceWith(m_xBuilder->weld_combo_box(u"replacewith"_ustr))
        , m_xMatchCase(m_xBuilder->weld_check_button(u"matchcase"_ustr))
        , m_xWholeWord(m_xBuilder->weld_check_button(u"wholeword"_ustr))
        , m_xModeNormal(m_xBuilder->weld_radio_button(u"normal"_ustr))
        , m_xModeExtended(m_xBuilder->weld_radio_button(u"extended"_ustr))
        , m_xModeRegex(m_xBuilder->weld_radio_button(u"regex"_ustr))
        , m_xWrap(m_xBuilder->weld_check_button(u"wrap"_ustr))
        , m_xBackward(m_xBuilder->weld_check_button(u"backward"_ustr))
        , m_xFindNext(m_xBuilder->weld_button(u"findnext"_ustr))
        , m_xFindPrevious(m_xBuilder->weld_button(u"findprevious"_ustr))
        , m_xReplaceOne(m_xBuilder->weld_button(u"replaceone"_ustr))
        , m_xReplaceAll(m_xBuilder->weld_button(u"replaceall"_ustr))
        , m_xClose(m_xBuilder->weld_button(u"close"_ustr))
    {
        if (!bReplace)
        {
            m_xReplaceLabel->hide();
            m_xReplaceWith->hide();
            m_xReplaceOne->hide();
            m_xReplaceAll->hide();
        }
    }

    void SetButtonHandler(const Link<weld::Button&, void>& rLink)
    {
        for (weld::Button* p : { m_xFindNext.get(), m_xFindPrevious.get(), m_xReplaceOne.get(),
                                 m_xReplaceAll.get(), m_xClose.get() })
            p->connect_clicked(rLink);
    }

    void SetActivateHandlers(const Link<weld::ComboBox&, bool>& rFindLink,
                             const Link<weld::ComboBox&, bool>& rReplaceLink)
    {
        m_xFindWhat->connect_entry_activate(rFindLink);
        m_xReplaceWith->connect_entry_activate(rReplaceLink);
    }

    void SetHistories(const std::vector<OUString>& rFindHistory,
                      const std::vector<OUString>& rReplaceHistory)
    {
        FillHistory(*m_xFindWhat, rFindHistory);
        FillHistory(*m_xReplaceWith, rReplaceHistory);
    }

    PageState Get() const
    {
        PageState aState;
        aState.aFindWhat = m_xFindWhat->get_active_text();
        aState.aReplaceWith = m_xReplaceWith->get_active_text();
        aState.bMatchCase = m_xMatchCase->get_active();
        aState.bWholeWord = m_xWholeWord->get_active();
        if (m_xModeRegex->get_active())
            aState.eMode = FindMode::Regex;
        else if (m_xModeExtended->get_active())
            aState.eMode = FindMode::Extended;
        else
            aState.eMode = FindMode::Normal;
        aState.bBackward = m_xBackward->get_active();
        aState.bWrapAround = m_xWrap->get_active();
        return aState;
    }

    void Set(const PageState& rState)
    {
        m_xFindWhat->set_entry_text(rState.aFindWhat);
        m_xReplaceWith->set_entry_text(rState.aReplaceWith);
        m_xMatchCase->set_active(rState.bMatchCase);
        m_xWholeWord->set_active(rState.bWholeWord);
        m_xModeNormal->set_active(rState.eMode == FindMode::Normal);
        m_xModeExtended->set_active(rState.eMode == FindMode::Extended);
        m_xModeRegex->set_active(rState.eMode == FindMode::Regex);
        m_xWrap->set_active(rState.bWrapAround);
        m_xBackward->set_active(rState.bBackward);
    }

    void SetReplaceSensitive(bool bSensitive)
    {
        m_xReplaceOne->set_sensitive(bSensitive);
        m_xReplaceAll->set_sensitive(bSensitive);
    }

    void FocusFindWhat() { m_xFindWhat->grab_focus(); }
    void FocusReplaceWith() { m_xReplaceWith->grab_focus(); }
    void SelectFindText() { m_xFindWhat->select_entry_region(0, -1); }

    weld::Button* FindNextButton() { return m_xFindNext.get(); }
    weld::Button* FindPreviousButton() { return m_xFindPrevious.get(); }
    weld::Button* ReplaceOneButton() { return m_xReplaceOne.get(); }
    weld::Button* ReplaceAllButton() { return m_xReplaceAll.get(); }
    weld::Button* CloseButton() { return m_xClose.get(); }

private:
    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Container> m_xRoot;
    std::unique_ptr<weld::ComboBox> m_xFindWhat;
    std::unique_ptr<weld::Label> m_xReplaceLabel;
    std::unique_ptr<weld::ComboBox> m_xReplaceWith;
    std::unique_ptr<weld::CheckButton> m_xMatchCase;
    std::unique_ptr<weld::CheckButton> m_xWholeWord;
    std::unique_ptr<weld::RadioButton> m_xModeNormal;
    std::unique_ptr<weld::RadioButton> m_xModeExtended;
    std::unique_ptr<weld::RadioButton> m_xModeRegex;
    std::unique_ptr<weld::CheckButton> m_xWrap;
    std::unique_ptr<weld::CheckButton> m_xBackward;
    std::unique_ptr<weld::Button> m_xFindNext;
    std::unique_ptr<weld::Button> m_xFindPrevious;
    std::unique_ptr<weld::Button> m_xReplaceOne;
    std::unique_ptr<weld::Button> m_xReplaceAll;
    std::unique_ptr<weld::Button> m_xClose;
};

class FindReplaceDialog
{
public:
    FindReplaceDialog(weld::Window* pParent, EditorPanel& rPanel, bool bReplace)
        : m_xBuilder(Application::CreateBuilder(pParent, u"scribe/ui/finddialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"FindDialog"_ustr))
        , m_xTabs(m_xBuilder->weld_notebook(u"tabs"_ustr))
        , m_pFindHost(m_xTabs->get_page(u"findtab"_ustr))
        , m_pReplaceHost(m_xTabs->get_page(u"replacetab"_ustr))
        , m_aFindPage(m_pFindHost, false)
        , m_aReplacePage(m_pReplaceHost, true)
        , m_xStatus(m_xBuilder->weld_label(u"status"_ustr))
        , m_rPanel(rPanel)
    {
        // VCL draws a tab as its text plus a fixed small margin; one blank on
        // each side widens the tab without changing the page's name.
        for (const OUString& rIdent : { u"findtab"_ustr, u"replacetab"_ustr })
        {
            const OUString aLabel = m_xTabs->get_tab_label_text(rIdent);
            m_xTabs->set_tab_label_text(rIdent, u" "_ustr + aLabel + u" "_ustr);
        }

        const BehaviorSettings aSettings = Settings::GetBehavior();
        m_aFindPage.SetHistories(aSettings.aFindHistory, aSettings.aReplaceHistory);
        m_aReplacePage.SetHistories(aSettings.aFindHistory, aSettings.aReplaceHistory);

        // A word selected in the text is what the user most likely came to look
        // for; the last search is the answer when nothing is selected.
        PageState aState;
        const OUString aSelected = m_rPanel.SelectedText();
        if (!aSelected.isEmpty() && aSelected.indexOf('\n') < 0 && aSelected.indexOf('\r') < 0)
            aState.aFindWhat = aSelected;
        else if (!aSettings.aFindHistory.empty())
            aState.aFindWhat = aSettings.aFindHistory.front();
        if (!aSettings.aReplaceHistory.empty())
            aState.aReplaceWith = aSettings.aReplaceHistory.front();
        aState.bMatchCase = aSettings.bFindMatchCase;
        aState.bWholeWord = aSettings.bFindWholeWord;
        switch (aSettings.nFindMode)
        {
            case BehaviorSettings::FindExtended:
                aState.eMode = FindMode::Extended;
                break;
            case BehaviorSettings::FindRegex:
                aState.eMode = FindMode::Regex;
                break;
            default:
                aState.eMode = FindMode::Normal;
                break;
        }
        aState.bBackward = aSettings.bFindBackward;
        aState.bWrapAround = aSettings.bFindWrapAround;
        m_aFindPage.Set(aState);
        m_aReplacePage.Set(aState);

        if (m_rPanel.IsObserveMode())
        {
            m_aFindPage.SetReplaceSensitive(false);
            m_aReplacePage.SetReplaceSensitive(false);
        }

        m_aFindPage.SetButtonHandler(LINK(this, FindReplaceDialog, ButtonHdl));
        m_aReplacePage.SetButtonHandler(LINK(this, FindReplaceDialog, ButtonHdl));
        m_aFindPage.SetActivateHandlers(LINK(this, FindReplaceDialog, FindActivateHdl),
                                        LINK(this, FindReplaceDialog, ReplaceActivateHdl));
        m_aReplacePage.SetActivateHandlers(LINK(this, FindReplaceDialog, FindActivateHdl),
                                           LINK(this, FindReplaceDialog, ReplaceActivateHdl));

        m_xTabs->connect_enter_page(LINK(this, FindReplaceDialog, TabHdl));
        m_nPage = bReplace ? 1 : 0;
        m_xTabs->set_current_page(m_nPage);
        if (bReplace && !aState.aFindWhat.isEmpty())
            Active().FocusReplaceWith();
        else
            Active().FocusFindWhat();
        Active().SelectFindText();
    }

    void Run()
    {
        Settings::RestoreDialog(*m_xDialog, u"find"_ustr);
        m_xDialog->run();
        Settings::SaveDialog(*m_xDialog, u"find"_ustr);
        Persist(false, false);
    }

private:
    DECL_LINK(TabHdl, const OUString&, void);
    DECL_LINK(ButtonHdl, weld::Button&, void);
    DECL_LINK(FindActivateHdl, weld::ComboBox&, bool);
    DECL_LINK(ReplaceActivateHdl, weld::ComboBox&, bool);

    FindPage& Active() { return m_nPage == 1 ? m_aReplacePage : m_aFindPage; }

    static FindOptions OptionsOf(const PageState& rState)
    {
        FindOptions aOptions;
        aOptions.bMatchCase = rState.bMatchCase;
        aOptions.bWholeWord = rState.bWholeWord;
        aOptions.eMode = rState.eMode;
        aOptions.bBackward = rState.bBackward;
        aOptions.bWrapAround = rState.bWrapAround;
        return aOptions;
    }

    /// Writes the choices and, when an action asked for them, the texts onto
    /// the top of their histories.  Read again instead of keeping a copy: the
    /// Options window writes the same file, and a whole-file write from stale
    /// data would drop what it changed while this dialog was open.
    void Persist(bool bRememberSearch, bool bRememberReplace)
    {
        const PageState aState = Active().Get();
        BehaviorSettings aSettings = Settings::GetBehavior();
        if (bRememberSearch)
            Remember(aSettings.aFindHistory, aState.aFindWhat);
        if (bRememberReplace)
            Remember(aSettings.aReplaceHistory, aState.aReplaceWith);
        aSettings.bFindMatchCase = aState.bMatchCase;
        aSettings.bFindWholeWord = aState.bWholeWord;
        aSettings.bFindRegex = aState.eMode == FindMode::Regex;
        aSettings.nFindMode = aState.eMode == FindMode::Extended ? BehaviorSettings::FindExtended
                             : aState.eMode == FindMode::Regex  ? BehaviorSettings::FindRegex
                                                                 : BehaviorSettings::FindNormal;
        aSettings.bFindBackward = aState.bBackward;
        aSettings.bFindWrapAround = aState.bWrapAround;
        Settings::SetBehavior(aSettings);
    }

    void Say(const OUString& rText) { m_xStatus->set_label(rText); }

    void SayOutcome(const FindOutcome& rOutcome)
    {
        switch (rOutcome.eStatus)
        {
            case FindStatus::Found:
                Say(OUString());
                break;
            case FindStatus::NotFound:
                Say(u"No matches found."_ustr);
                break;
            case FindStatus::Empty:
                Say(u"Type what to find."_ustr);
                break;
            case FindStatus::InvalidPattern:
                Say(u"The regular expression is not valid."_ustr);
                break;
            case FindStatus::InvalidReplacement:
                Say(u"The replacement refers to a group that does not exist."_ustr);
                break;
            case FindStatus::ReadOnly:
                Say(u"This tab is being observed, not edited."_ustr);
                break;
        }
    }

    void Find(bool bBackward)
    {
        const PageState aState = Active().Get();
        Persist(true, false);
        if (aState.aFindWhat.isEmpty())
        {
            Say(u"Type what to find."_ustr);
            return;
        }
        SayOutcome(m_rPanel.FindNext(aState.aFindWhat, OptionsOf(aState), bBackward));
    }

    void ReplaceOne()
    {
        const PageState aState = Active().Get();
        Persist(true, true);
        if (aState.aFindWhat.isEmpty())
        {
            Say(u"Type what to find."_ustr);
            return;
        }
        const FindOptions aOptions = OptionsOf(aState);
        const FindOutcome aOutcome
            = m_rPanel.ReplaceSelection(aState.aFindWhat, aState.aReplaceWith, aOptions);
        if (aOutcome.eStatus == FindStatus::NotFound)
        {
            // Nothing chosen that is a match: Replace first selects the next one.
            SayOutcome(m_rPanel.FindNext(aState.aFindWhat, aOptions, aState.bBackward));
            return;
        }
        if (aOutcome.eStatus != FindStatus::Found)
        {
            SayOutcome(aOutcome);
            return;
        }
        const FindOutcome aNext
            = m_rPanel.FindNext(aState.aFindWhat, aOptions, aState.bBackward);
        if (aNext.eStatus == FindStatus::NotFound)
            Say(u"Replaced 1 occurrence; no more matches."_ustr);
        else
            Say(u"Replaced 1 occurrence."_ustr);
    }

    void ReplaceEverywhere()
    {
        const PageState aState = Active().Get();
        Persist(true, true);
        if (aState.aFindWhat.isEmpty())
        {
            Say(u"Type what to find."_ustr);
            return;
        }
        const FindOutcome aOutcome
            = m_rPanel.ReplaceAll(aState.aFindWhat, aState.aReplaceWith, OptionsOf(aState));
        if (aOutcome.eStatus == FindStatus::Found)
        {
            Say(aOutcome.nReplaced == 1
                    ? u"Replaced 1 occurrence."_ustr
                    : u"Replaced "_ustr + OUString::number(aOutcome.nReplaced)
                          + u" occurrences."_ustr);
            return;
        }
        SayOutcome(aOutcome);
    }

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::Notebook> m_xTabs;
    weld::Container* m_pFindHost;
    weld::Container* m_pReplaceHost;
    FindPage m_aFindPage;
    FindPage m_aReplacePage;
    std::unique_ptr<weld::Label> m_xStatus;
    EditorPanel& m_rPanel;
    int m_nPage = 0;
};

IMPL_LINK(FindReplaceDialog, TabHdl, const OUString&, rIdent, void)
{
    const int nPage = m_xTabs->get_page_index(rIdent);
    if (nPage == m_nPage)
        return;
    const PageState aState = Active().Get();
    m_nPage = nPage;
    Active().Set(aState);
    Say(OUString());
    Active().FocusFindWhat();
}

IMPL_LINK(FindReplaceDialog, ButtonHdl, weld::Button&, rButton, void)
{
    FindPage& rPage = Active();
    if (&rButton == rPage.FindNextButton())
        Find(Active().Get().bBackward);
    else if (&rButton == rPage.FindPreviousButton())
        Find(!Active().Get().bBackward);
    else if (&rButton == rPage.ReplaceOneButton())
        ReplaceOne();
    else if (&rButton == rPage.ReplaceAllButton())
        ReplaceEverywhere();
    else if (&rButton == rPage.CloseButton())
        m_xDialog->response(RET_CANCEL);
}

IMPL_LINK_NOARG(FindReplaceDialog, FindActivateHdl, weld::ComboBox&, bool)
{
    Find(Active().Get().bBackward);
    return true;
}

IMPL_LINK_NOARG(FindReplaceDialog, ReplaceActivateHdl, weld::ComboBox&, bool)
{
    ReplaceOne();
    return true;
}
}

void RunFindDialog(weld::Window* pParent, EditorPanel& rPanel, bool bReplace)
{
    FindReplaceDialog(pParent, rPanel, bReplace).Run();
}
}
