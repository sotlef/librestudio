/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "windowsdialog.hxx"

#include "editpanel.hxx"

#include <tools/urlobj.hxx>
#include <vcl/svapp.hxx>
#include <vcl/vclenum.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Button.hxx>
#include <vcl/weld/Dialog.hxx>
#include <vcl/weld/TreeView.hxx>

#include <algorithm>
#include <memory>
#include <vector>

namespace scribe
{
namespace
{
enum
{
    COL_NAME,
    COL_PATH
};

class WindowsDialog
{
public:
    WindowsDialog(weld::Window* pParent, EditorPanel& rPanel)
        : m_xBuilder(Application::CreateBuilder(pParent, u"scribe/ui/windowsdialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"WindowsDialog"_ustr))
        , m_xTabs(m_xBuilder->weld_tree_view(u"tabs"_ustr))
        , m_xActivate(m_xBuilder->weld_button(u"activate"_ustr))
        , m_xSave(m_xBuilder->weld_button(u"save"_ustr))
        , m_xClose(m_xBuilder->weld_button(u"closewindows"_ustr))
        , m_rPanel(rPanel)
    {
        m_xTabs->set_selection_mode(SelectionMode::Multiple);
        m_xTabs->connect_selection_changed(LINK(this, WindowsDialog, SelectionHdl));
        m_xTabs->connect_item_activated(LINK(this, WindowsDialog, ActivatedHdl));
        m_xActivate->connect_clicked(LINK(this, WindowsDialog, ButtonHdl));
        m_xSave->connect_clicked(LINK(this, WindowsDialog, ButtonHdl));
        m_xClose->connect_clicked(LINK(this, WindowsDialog, ButtonHdl));
        Fill();
    }

    void Run() { m_xDialog->run(); }

private:
    DECL_LINK(SelectionHdl, weld::ItemView&, void);
    DECL_LINK(ActivatedHdl, const weld::TreeIter&, bool);
    DECL_LINK(ButtonHdl, weld::Button&, void);

    /// The tabs, in the order of the strip; those of pChosen are chosen (the tab on
    /// show when none are given).  A changed tab's name ends in *, as it does in the
    /// menu and on the tab itself.
    void Fill(const std::vector<OUString>* pChosen = nullptr)
    {
        const OUString aCurrent = m_rPanel.CurrentUrl();
        m_xTabs->freeze();
        m_xTabs->clear();
        std::vector<std::unique_ptr<weld::TreeIter>> aToChoose;
        for (const TabEntry& rTab : m_rPanel.MenuTabs())
        {
            const INetURLObject aUrl(rTab.aUrl);
            OUString aName = rTab.aLabel;
            if (aName.isEmpty())
                aName = aUrl.GetLastName(INetURLObject::DecodeMechanism::WithCharset);
            if (rTab.bModified)
                aName += "*";
            // An untitled tab's own file is the scratch file Scribe keeps its text
            // in, which is no answer to "where is this document" -- the row says so
            // instead of printing a path the user never chose.
            OUString aPath = m_rPanel.IsUntitled(rTab.aUrl)
                                  ? u"(no file of its own yet)"_ustr
                                  : aUrl.getFSysPath(FSysStyle::Detect);
            if (aPath.isEmpty())
                aPath = rTab.aUrl;

            auto xRow = m_xTabs->make_iterator();
            m_xTabs->insert(nullptr, -1, &aName, &rTab.aUrl, nullptr, nullptr, false, xRow.get());
            m_xTabs->set_text(*xRow, aPath, COL_PATH);
            if (pChosen ? std::find(pChosen->begin(), pChosen->end(), rTab.aUrl)
                              != pChosen->end()
                        : rTab.aUrl == aCurrent)
                aToChoose.push_back(m_xTabs->make_iterator(xRow.get()));
        }
        m_xTabs->thaw();
        FitNameColumn();
        // after thaw: a frozen tree view has nothing to select in
        for (const auto& rRow : aToChoose)
            m_xTabs->select(*rRow);
        UpdateButtons();
    }

    /// The Name column is as wide as its longest name (and the heading), so that the
    /// names are read whole when the dialog opens; Path has the rest.  The widest
    /// width is limited, so that one very long name does not push Path out.
    void FitNameColumn()
    {
        constexpr int Padding = 28; // the cell's own room, and the column separator
        constexpr int Widest = 420;
        int nWidth = m_xTabs->get_pixel_size(m_xTabs->get_column_title(COL_NAME)).Width();
        for (int i = 0; i < m_xTabs->n_children(); ++i)
            nWidth = std::max(nWidth,
                              int(m_xTabs->get_pixel_size(m_xTabs->get_text(i, COL_NAME)).Width()));
        m_xTabs->set_column_fixed_widths({ std::min(nWidth + Padding, Widest) });
    }

    /// the URLs of the chosen rows, in the order of the table
    std::vector<OUString> Chosen() const
    {
        std::vector<OUString> aChosen;
        for (int nRow : m_xTabs->get_selected_rows())
            aChosen.push_back(m_xTabs->get_id(nRow));
        return aChosen;
    }

    void UpdateButtons()
    {
        const int nChosen = m_xTabs->count_selected_rows();
        // one tab comes to the front; any number can be saved or closed
        m_xActivate->set_sensitive(nChosen == 1);
        m_xSave->set_sensitive(nChosen >= 1);
        m_xClose->set_sensitive(nChosen >= 1);
    }

    void Activate()
    {
        const std::vector<OUString> aChosen = Chosen();
        if (aChosen.size() != 1)
            return;
        // The panel's own way of showing a tab, so the bar and the session follow it
        // the way they follow a click on the tab.
        m_rPanel.ShowTab(aChosen.front());
        m_xDialog->response(RET_OK);
    }

    void Save()
    {
        const std::vector<OUString> aChosen = Chosen();
        for (const OUString& rUrl : aChosen)
            m_rPanel.SaveDocument(rUrl); // asks an untitled tab for a name, as File
                                         // > Save does
        // the names lose their *, and the same tabs stay chosen
        Fill(&aChosen);
    }

    void CloseChosen()
    {
        // each tab is closed as the user closes it, with the question for a changed
        // document; Cancel there stops the rest
        for (const OUString& rUrl : Chosen())
            if (!m_rPanel.CloseTab(rUrl))
                break;
        Fill();
    }

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::TreeView> m_xTabs;
    std::unique_ptr<weld::Button> m_xActivate;
    std::unique_ptr<weld::Button> m_xSave;
    std::unique_ptr<weld::Button> m_xClose;
    EditorPanel& m_rPanel;
};

IMPL_LINK_NOARG(WindowsDialog, SelectionHdl, weld::ItemView&, void) { UpdateButtons(); }

IMPL_LINK_NOARG(WindowsDialog, ActivatedHdl, const weld::TreeIter&, bool)
{
    Activate();
    return true;
}

IMPL_LINK(WindowsDialog, ButtonHdl, weld::Button&, rButton, void)
{
    if (&rButton == m_xActivate.get())
        Activate();
    else if (&rButton == m_xSave.get())
        Save();
    else if (&rButton == m_xClose.get())
        CloseChosen();
}
}

void RunWindowsDialog(weld::Window* pParent, EditorPanel& rPanel)
{
    WindowsDialog(pParent, rPanel).Run();
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
