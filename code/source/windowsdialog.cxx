/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "windowsdialog.hxx"
#include "settings.hxx"
#include "workbench.hxx"

#include <com/sun/star/code/document/DocumentState.hpp>
#include <com/sun/star/code/document/XDocument.hpp>
#include <com/sun/star/code/document/XDocumentManager.hpp>
#include <com/sun/star/code/document/theDocumentManager.hpp>
#include <comphelper/processfactory.hxx>
#include <sal/log.hxx>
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

using namespace css;

namespace code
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
    explicit WindowsDialog(weld::Window* pParent)
        : m_xBuilder(Application::CreateBuilder(pParent, u"code/ui/windowsdialog.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"WindowsDialog"_ustr))
        , m_xTabs(m_xBuilder->weld_tree_view(u"tabs"_ustr))
        , m_xActivate(m_xBuilder->weld_button(u"activate"_ustr))
        , m_xSave(m_xBuilder->weld_button(u"save"_ustr))
        , m_xClose(m_xBuilder->weld_button(u"closewindows"_ustr))
    {
        m_xTabs->set_selection_mode(SelectionMode::Multiple);
        m_xTabs->connect_selection_changed(LINK(this, WindowsDialog, SelectionHdl));
        m_xTabs->connect_item_activated(LINK(this, WindowsDialog, ActivatedHdl));
        m_xActivate->connect_clicked(LINK(this, WindowsDialog, ButtonHdl));
        m_xSave->connect_clicked(LINK(this, WindowsDialog, ButtonHdl));
        m_xClose->connect_clicked(LINK(this, WindowsDialog, ButtonHdl));
        Fill();
    }

    void Run()
    {
        Settings::RestoreDialog(*m_xDialog, u"windows"_ustr);
        m_xDialog->run();
        Settings::SaveDialog(*m_xDialog, u"windows"_ustr);
    }

private:
    DECL_LINK(SelectionHdl, weld::ItemView&, void);
    DECL_LINK(ActivatedHdl, const weld::TreeIter&, bool);
    DECL_LINK(ButtonHdl, weld::Button&, void);

    static uno::Reference<css::code::frontend::XEditorHost> Host()
    {
        Workbench* pWorkbench = Workbench::Instance();
        return pWorkbench ? pWorkbench->getEditorHost()
                          : uno::Reference<css::code::frontend::XEditorHost>();
    }

    static bool IsModified(const OUString& rUrl)
    {
        try
        {
            const auto xDocument = css::code::document::theDocumentManager::get(
                                       comphelper::getProcessComponentContext())
                                       ->getDocument(rUrl);
            return xDocument.is()
                   && xDocument->getState() == css::code::document::DocumentState_MODIFIED;
        }
        catch (const uno::Exception&)
        {
            return false;
        }
    }

    /// the open tabs, in the order of the tab strip; those of pChosen are chosen
    /// (the tab on show if none are given).  A changed document's name ends in *.
    void Fill(const std::vector<OUString>* pChosen = nullptr)
    {
        const OUString aCurrent = Workbench::Instance() ? Workbench::Instance()->CurrentDocumentUrl()
                                                        : OUString();
        m_xTabs->freeze();
        m_xTabs->clear();
        std::vector<std::unique_ptr<weld::TreeIter>> aToChoose;
        if (auto xHost = Host())
            for (const OUString& rUrl : xHost->getOpenTabs())
            {
                const INetURLObject aUrl(rUrl);
                OUString aPath = aUrl.getFSysPath(FSysStyle::Detect);
                if (aPath.isEmpty())
                    aPath = rUrl;
                auto xRow = m_xTabs->make_iterator();
                OUString aName = aUrl.GetLastName(INetURLObject::DecodeMechanism::WithCharset);
                if (IsModified(rUrl))
                    aName += "*";
                m_xTabs->insert(nullptr, -1, &aName, &rUrl, nullptr, nullptr, false, xRow.get());
                m_xTabs->set_text(*xRow, aPath, COL_PATH);
                if (pChosen ? std::find(pChosen->begin(), pChosen->end(), rUrl) != pChosen->end()
                            : rUrl == aCurrent)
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
            nWidth = std::max(nWidth, int(m_xTabs->get_pixel_size(m_xTabs->get_text(i, COL_NAME)).Width()));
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
        if (auto xHost = Host())
            xHost->openDocument(aChosen.front());
        m_xDialog->response(RET_OK);
    }

    void Save()
    {
        auto xDocuments = css::code::document::theDocumentManager::get(
            comphelper::getProcessComponentContext());
        const std::vector<OUString> aChosen = Chosen();
        for (const OUString& rUrl : aChosen)
        {
            try
            {
                const auto xDocument = xDocuments->getDocument(rUrl);
                if (xDocument.is()
                    && xDocument->getState() == css::code::document::DocumentState_MODIFIED)
                    xDocument->save();
            }
            catch (const uno::Exception& rException)
            {
                SAL_WARN("code", "cannot save " << rUrl << ": " << rException.Message);
                if (Workbench* pWorkbench = Workbench::Instance())
                    pWorkbench->showMessage(u"Cannot save: "_ustr + rException.Message, 8000);
            }
        }
        // the names lose their *, and the same tabs stay chosen
        Fill(&aChosen);
    }

    void CloseChosen()
    {
        Workbench* pWorkbench = Workbench::Instance();
        if (!pWorkbench)
            return;
        // each tab is closed as the user closes it, with the question for a
        // changed document; Cancel there stops the rest
        for (const OUString& rUrl : Chosen())
            if (!pWorkbench->CloseTab(rUrl))
                break;
        Fill();
    }

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::TreeView> m_xTabs;
    std::unique_ptr<weld::Button> m_xActivate;
    std::unique_ptr<weld::Button> m_xSave;
    std::unique_ptr<weld::Button> m_xClose;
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

void RunWindowsDialog(weld::Window* pParent) { WindowsDialog(pParent).Run(); }
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
