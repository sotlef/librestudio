/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "macrodialogs.hxx"

#include "macromanager.hxx"

#include <sal/log.hxx>
#include <vcl/svapp.hxx>
#include <vcl/vclenum.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Button.hxx>
#include <vcl/weld/Dialog.hxx>
#include <vcl/weld/Entry.hxx>
#include <vcl/weld/Label.hxx>
#include <vcl/weld/TreeView.hxx>

#include <memory>
#include <vector>

namespace scribe
{
namespace
{
/// "4 commands", the second column of the list and the wording of a few messages.
OUString StepsText(sal_Int32 nSteps)
{
    return OUString::number(nSteps) + (nSteps == 1 ? u" command"_ustr : u" commands"_ustr);
}

// --- Macros > Save Recording ------------------------------------------------

class SaveMacroDialog
{
public:
    SaveMacroDialog(weld::Widget* pParent, sal_Int32 nSteps)
        : m_xBuilder(Application::CreateBuilder(pParent, u"scribe/ui/macrosavedialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"SaveMacroDialog"_ustr))
        , m_xExplain(m_xBuilder->weld_label(u"explain"_ustr))
        , mName(m_xBuilder->weld_entry(u"name"_ustr))
    {
        // Said here rather than after the dialog closes: how many commands the
        // recording caught is the thing a user weighs the name against.
        m_xExplain->set_label(u"This recording holds "_ustr + StepsText(nSteps)
                              + u". Name it:"_ustr);
        mName->set_text(SuggestedName());
        mName->grab_focus();
        // The entry has to be asked for this itself: a GtkEntry eats Return, so
        // the dialog's default button never sees it.  Measured -- Enter left the
        // dialog open with a name typed into it, which is the one thing a name
        // box must not do to the work a user is in the middle of.
        mName->connect_activate(LINK(this, SaveMacroDialog, AcceptHdl));
    }

    /// RET_OK gives the name the user typed, trimmed; anything else gives nothing.
    OUString Run()
    {
        if (m_xDialog->run() != RET_OK)
            return OUString();
        return mName->get_text().trim();
    }

private:
    DECL_LINK(AcceptHdl, weld::Entry&, bool);

    /// "Macro 3", the first of those that is not saved under already -- a name to
    /// edit beats an empty box to think about.
    static OUString SuggestedName()
    {
        for (sal_Int32 nNumber = 1; nNumber < 1000; ++nNumber)
        {
            const OUString aName = u"Macro "_ustr + OUString::number(nNumber);
            bool bTaken = false;
            for (const Macro& rMacro : MacroManager::Get().Macros())
                if (rMacro.aName == aName)
                    bTaken = true;
            if (!bTaken)
                return aName;
        }
        return u"Macro"_ustr;
    }

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::Label> m_xExplain;
    std::unique_ptr<weld::Entry> mName;
};

IMPL_LINK_NOARG(SaveMacroDialog, AcceptHdl, weld::Entry&, bool)
{
    // Enter in the name box is the whole answer -- the same thing as pressing OK.
    m_xDialog->response(RET_OK);
    return true;
}

// --- Macros > Manage Macros -------------------------------------------------

class ManageMacrosDialog
{
public:
    explicit ManageMacrosDialog(weld::Widget* pParent)
        : m_xBuilder(Application::CreateBuilder(pParent, u"scribe/ui/macromanagedialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"ManageMacrosDialog"_ustr))
        , m_xExplain(m_xBuilder->weld_label(u"explain"_ustr))
        , m_xList(m_xBuilder->weld_tree_view(u"macros"_ustr))
        , m_xRun(m_xBuilder->weld_button(u"run"_ustr))
        , m_xRemove(m_xBuilder->weld_button(u"remove"_ustr))
    {
        m_xList->set_selection_mode(SelectionMode::Single);
        m_xList->connect_selection_changed(LINK(this, ManageMacrosDialog, SelectionHdl));
        m_xList->connect_item_activated(LINK(this, ManageMacrosDialog, ActivatedHdl));
        m_xRun->connect_clicked(LINK(this, ManageMacrosDialog, ButtonHdl));
        m_xRemove->connect_clicked(LINK(this, ManageMacrosDialog, ButtonHdl));
        Fill();
    }

    /// the macro the user chose to run, empty when they did not choose one
    OUString Run()
    {
        // The window is closed and destroyed before the caller dispatches anything:
        // commands replayed behind a modal dialog of their own are work the user
        // cannot see happening.
        if (m_xDialog->run() != RET_OK)
            return OUString();
        return Chosen();
    }

private:
    DECL_LINK(SelectionHdl, weld::ItemView&, void);
    DECL_LINK(ActivatedHdl, const weld::TreeIter&, bool);
    DECL_LINK(ButtonHdl, weld::Button&, void);

    void Fill()
    {
        m_xList->freeze();
        m_xList->clear();
        for (const Macro& rMacro : MacroManager::Get().Macros())
        {
            auto xRow = m_xList->make_iterator();
            // The name twice: once for the user to read, once as the id the
            // buttons ask the manager with.  The count is the second column so
            // that a two-command macro and a thirty-command one can be told
            // apart before running either.
            m_xList->insert(nullptr, -1, &rMacro.aName, &rMacro.aName, nullptr, nullptr, false,
                            xRow.get());
            m_xList->set_text(*xRow, StepsText(sal_Int32(rMacro.aSteps.size())), 1);
        }
        m_xList->thaw();

        const sal_Int32 nSaved = sal_Int32(MacroManager::Get().Macros().size());
        m_xExplain->set_label(
            nSaved == 0
                ? u"Nothing is saved yet. Record the commands and save the recording under a name."_ustr
                : u"Macros saved in this copy of Scribe:"_ustr);
        UpdateButtons();
    }

    /// the name on the chosen row, empty when none is
    OUString Chosen() const
    {
        const std::vector<int> aRows = m_xList->get_selected_rows();
        if (aRows.empty())
            return OUString();
        return m_xList->get_id(aRows.front());
    }

    void UpdateButtons()
    {
        const bool bChosen = m_xList->count_selected_rows() == 1;
        m_xRun->set_sensitive(bChosen);
        m_xRemove->set_sensitive(bChosen);
    }

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::Label> m_xExplain;
    std::unique_ptr<weld::TreeView> m_xList;
    std::unique_ptr<weld::Button> m_xRun;
    std::unique_ptr<weld::Button> m_xRemove;
};

IMPL_LINK_NOARG(ManageMacrosDialog, SelectionHdl, weld::ItemView&, void) { UpdateButtons(); }

IMPL_LINK(ManageMacrosDialog, ActivatedHdl, const weld::TreeIter&, rIter, bool)
{
    // Double-clicking a name is wanting it run, the way it is in every other list
    // of things to do here.
    m_xDialog->response(RET_OK);
    return true;
}

IMPL_LINK(ManageMacrosDialog, ButtonHdl, weld::Button&, rButton, void)
{
    if (&rButton == m_xRun.get())
    {
        m_xDialog->response(RET_OK);
        return;
    }
    // Removed at once, and the list refilled: the alternative -- a mark and a
    // button that means "now do what I marked" -- is one more thing to remember
    // for something that cannot be undone anyway.
    const OUString aName = Chosen();
    if (!aName.isEmpty())
        MacroManager::Get().RemoveMacro(aName);
    Fill();
}
}

OUString PickMacroName(weld::Widget* rParent, sal_Int32 nSteps)
{
    if (!rParent)
        return OUString();
    return SaveMacroDialog(rParent, nSteps).Run();
}

OUString ManageMacros(weld::Widget* rParent)
{
    if (!rParent)
        return OUString();
    return ManageMacrosDialog(rParent).Run();
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
