/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "optionsdialog.hxx"
#include "optionspage.hxx"
#include "settings.hxx"

#include <rtl/ustrbuf.hxx>
#include <vcl/svapp.hxx>
#include <vcl/vclenum.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/CheckButton.hxx>
#include <vcl/weld/Container.hxx>
#include <vcl/weld/Dialog.hxx>
#include <vcl/weld/Entry.hxx>
#include <vcl/weld/Label.hxx>
#include <vcl/weld/TreeView.hxx>

#include <com/sun/star/util/SearchAlgorithms2.hpp>
#include <com/sun/star/util/SearchFlags.hpp>
#include <i18nutil/searchopt.hxx>
#include <unotools/textsearch.hxx>
#include <vcl/timer.hxx>

#include <map>
#include <vector>

namespace code
{
OptionsPage::OptionsPage(weld::Container* pHost, const OUString& rUiFile, const OUString& rRootId,
                         const OUString& rUiDir)
    : m_xBuilder(Application::CreateBuilder(pHost, rUiDir + rUiFile))
    , m_xRoot(m_xBuilder->weld_container(rRootId))
{
    // hidden until the tree chooses it: the pages all live in the dialog's page
    // area, and only one of them is shown
    m_xRoot->hide();
}

OptionsPage::~OptionsPage() = default;

void OptionsPage::Show(bool bShow)
{
    if (bShow)
        m_xRoot->show();
    else
        m_xRoot->hide();
}

OUString OptionsPage::GetStrings(std::initializer_list<OUString> aLabels,
                                 std::initializer_list<OUString> aCheckButtons)
{
    OUStringBuffer aAll;
    for (const OUString& rId : aLabels)
        if (auto xLabel = m_xBuilder->weld_label(rId))
            aAll.append(xLabel->get_label() + " ");
    for (const OUString& rId : aCheckButtons)
        if (auto xCheck = m_xBuilder->weld_check_button(rId))
            aAll.append(xCheck->get_label() + " ");
    // the mnemonic marks are not part of the words
    return aAll.makeStringAndClear().replaceAll("_", "");
}

namespace
{
/// the id of the page chosen last, for the next time the dialog opens.  "Code" and
/// "Scribe" share this class but are separate processes, each with one list of
/// pages, so one name here is all the dialog needs to remember
OUString LastPage;

class OptionsDialog
{
public:
    OptionsDialog(weld::Window* pParent, std::span<const OptionsPageInfo> aPages,
                  const OUString& rDialogUiFile)
        : m_xBuilder(Application::CreateBuilder(pParent, rDialogUiFile))
        , m_xDialog(m_xBuilder->weld_dialog(u"OptionsDialog"_ustr))
        , m_xSearch(m_xBuilder->weld_entry(u"searchEntry"_ustr))
        , m_xTree(m_xBuilder->weld_tree_view(u"pages"_ustr))
        , m_xHost(m_xBuilder->weld_container(u"pagehost"_ustr))
        , m_aInfo(aPages)
    {
        m_xSearch->set_placeholder_text(u"Type to search"_ustr);
        m_aSearchTimer.SetInvokeHandler(LINK(this, OptionsDialog, SearchTimerHdl));
        m_aSearchTimer.SetTimeout(500);
        m_xSearch->connect_changed(LINK(this, OptionsDialog, SearchHdl));
        m_xTree->connect_selection_changed(LINK(this, OptionsDialog, SelectHdl));
        // read before Populate: that shows a page to leave something in the page
        // area, and showing a page is how the dialog notes what was chosen, so by
        // the time Populate is done LastPage names the page it just showed rather
        // than the one this window is meant to come back to
        const OUString aLastPage = LastPage;
        Populate(OUString());
        Select(aLastPage);
    }

    bool Run()
    {
        Settings::RestoreDialog(*m_xDialog, u"options"_ustr);
        const short nResult = m_xDialog->run();
        Settings::SaveDialog(*m_xDialog, u"options"_ustr);
        if (nResult != RET_OK)
            return false;
        // only the pages the user opened can have changed
        for (auto& rPage : m_aPages)
            rPage.second->Store();
        return true;
    }

private:
    DECL_LINK(SelectHdl, weld::ItemView&, void);
    DECL_LINK(SearchHdl, weld::TextWidget&, void);
    DECL_LINK(SearchTimerHdl, Timer*, void);

    /// the parents' titles, the page's title and the texts of its widgets, as
    /// Tools > Options of the office applications searches them
    OUString SearchableText(const OptionsPageInfo& rInfo)
    {
        OUString aText;
        for (const OptionsPageInfo* p = FindInfo(OUString::createFromAscii(rInfo.pParentId)); p;
             p = FindInfo(OUString::createFromAscii(p->pParentId)))
            aText = OUString::createFromAscii(p->pTitle) + " " + aText;
        aText += OUString::createFromAscii(rInfo.pTitle) + " "
                 + PageOf(OUString::createFromAscii(rInfo.pId)).GetAllStrings();
        return aText;
    }

    /// fills the tree with the pages that match the filter (all of them when
    /// it is empty), headings only where a page below them is left
    void Populate(const OUString& rFilter)
    {
        const OUString aKeep = m_aCurrent;
        m_bPopulating = true;
        m_xTree->clear();
        m_aIters.clear();
        const OUString aFilter = rFilter.trim();
        std::unique_ptr<utl::TextSearch> xSearch;
        if (!aFilter.isEmpty())
        {
            i18nutil::SearchOptions2 aOptions;
            aOptions.AlgorithmType2 = css::util::SearchAlgorithms2::ABSOLUTE;
            aOptions.transliterateFlags |= TransliterationFlags::IGNORE_CASE;
            aOptions.searchFlag
                |= (css::util::SearchFlags::REG_NOT_BEGINOFLINE | css::util::SearchFlags::REG_NOT_ENDOFLINE);
            aOptions.searchString = aFilter;
            xSearch = std::make_unique<utl::TextSearch>(aOptions);
        }

        std::vector<bool> aShown;
        for (const OptionsPageInfo& rInfo : m_aInfo)
        {
            bool bMatch = rInfo.pCreate != nullptr;
            if (bMatch && xSearch)
            {
                const OUString aText = SearchableText(rInfo);
                sal_Int32 nStart = 0;
                sal_Int32 nEnd = aText.getLength();
                bMatch = xSearch->SearchForward(aText, &nStart, &nEnd);
            }
            aShown.push_back(bMatch);
        }
        // a heading stays for the pages below it
        const auto aPages = m_aInfo;
        for (size_t i = 0; i < aPages.size(); ++i)
            if (aShown[i])
                for (const OptionsPageInfo* p = FindInfo(OUString::createFromAscii(aPages[i].pParentId)); p;
                     p = FindInfo(OUString::createFromAscii(p->pParentId)))
                    aShown[p - aPages.data()] = true;

        // children come after their heading in the table
        std::map<OUString, std::unique_ptr<weld::TreeIter>> aHeadings;
        for (size_t i = 0; i < aPages.size(); ++i)
        {
            if (!aShown[i])
                continue;
            const OptionsPageInfo& rInfo = aPages[i];
            const OUString aId = OUString::createFromAscii(rInfo.pId);
            const OUString aTitle = OUString::createFromAscii(rInfo.pTitle);
            auto xIter = m_xTree->make_iterator();
            const auto aParentIt = aHeadings.find(OUString::createFromAscii(rInfo.pParentId));
            m_xTree->insert(aParentIt == aHeadings.end() ? nullptr : aParentIt->second.get(), -1,
                            &aTitle, &aId, nullptr, nullptr, false, xIter.get());
            m_aIters[aId] = m_xTree->make_iterator(xIter.get());
            if (!rInfo.pCreate)
                aHeadings[aId] = std::move(xIter);
        }
        for (const auto& rHeading : aHeadings)
            m_xTree->expand_row(*rHeading.second);
        m_bPopulating = false;

        // the page on show stays when it is still listed, else the first match
        if (m_aIters.count(aKeep))
            m_xTree->select(*m_aIters[aKeep]);
        else
            for (size_t i = 0; i < aPages.size(); ++i)
                if (aShown[i] && aPages[i].pCreate)
                {
                    const OUString aId = OUString::createFromAscii(aPages[i].pId);
                    m_xTree->select(*m_aIters[aId]);
                    Show(aId);
                    break;
                }
    }

    void Select(const OUString& rId) // the first time only
    {
        const OptionsPageInfo* pInfo = rId.isEmpty() ? nullptr : FindInfo(rId);
        if (pInfo)
            m_xTree->select(*m_aIters[rId]);
        else
            m_xTree->select(0);
        Show(pInfo ? rId : OUString::createFromAscii(m_aInfo[0].pId));
    }

    const OptionsPageInfo* FindInfo(const OUString& rId) const
    {
        for (const OptionsPageInfo& rInfo : m_aInfo)
            if (rId.equalsAscii(rInfo.pId))
                return &rInfo;
        return nullptr;
    }

    /// the page of an id, made when first needed
    OptionsPage& PageOf(const OUString& rId)
    {
        auto it = m_aPages.find(rId);
        if (it == m_aPages.end())
            it = m_aPages.emplace(rId, FindInfo(rId)->pCreate(m_xHost.get())).first;
        return *it->second;
    }

    /// shows the page of an id; a heading shows its first child's
    void Show(OUString aId)
    {
        const OptionsPageInfo* pInfo = FindInfo(aId);
        while (pInfo && !pInfo->pCreate)
        {
            const OptionsPageInfo* pChild = nullptr;
            for (const OptionsPageInfo& rInfo : m_aInfo)
                if (aId.equalsAscii(rInfo.pParentId))
                {
                    pChild = &rInfo;
                    break;
                }
            pInfo = pChild;
            if (pInfo)
                aId = OUString::createFromAscii(pInfo->pId);
        }
        if (!pInfo)
            return;
        for (auto& rPage : m_aPages)
            rPage.second->Show(false);
        PageOf(aId).Show(true);
        LastPage = m_aCurrent = aId;
    }

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::Entry> m_xSearch;
    std::unique_ptr<weld::TreeView> m_xTree;
    /// this application's pages, in the order they are listed
    const std::span<const OptionsPageInfo> m_aInfo;
    OUString m_aCurrent;
    bool m_bPopulating = false;
    Timer m_aSearchTimer{ "code::OptionsDialog search" };
    std::unique_ptr<weld::Container> m_xHost;
    std::map<OUString, std::unique_ptr<weld::TreeIter>> m_aIters;
    /// made when first shown
    std::map<OUString, std::unique_ptr<OptionsPage>> m_aPages;
};

IMPL_LINK(OptionsDialog, SelectHdl, weld::ItemView&, rView, void)
{
    if (m_bPopulating)
        return;
    const OUString aId = rView.get_selected_id();
    if (!aId.isEmpty())
        Show(aId);
}

// the tree is rebuilt once the user pauses typing, not on every key
IMPL_LINK_NOARG(OptionsDialog, SearchHdl, weld::TextWidget&, void) { m_aSearchTimer.Start(); }

IMPL_LINK_NOARG(OptionsDialog, SearchTimerHdl, Timer*, void) { Populate(m_xSearch->get_text()); }
}

bool RunOptionsDialog(weld::Window* pParent, std::span<const OptionsPageInfo> aPages,
                      const OUString& rDialogUiFile)
{
    return OptionsDialog(pParent, aPages, rDialogUiFile).Run();
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
