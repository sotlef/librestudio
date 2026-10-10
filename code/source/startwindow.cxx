/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "startwindow.hxx"
#include "recentprojects.hxx"
#include "settings.hxx"

#include <com/sun/star/code/project/XProjectFormatReader.hpp>
#include <com/sun/star/code/project/XProjectFormatRegistry.hpp>
#include <com/sun/star/code/project/theProjectFormatRegistry.hpp>
#include <comphelper/processfactory.hxx>
#include <osl/file.hxx>
#include <tools/urlobj.hxx>
#include <vcl/svapp.hxx>
#include <vcl/vclenum.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Button.hxx>
#include <vcl/weld/Dialog.hxx>
#include <vcl/weld/Entry.hxx>
#include <vcl/weld/LinkButton.hxx>
#include <vcl/weld/TextWidget.hxx>
#include <vcl/weld/TreeView.hxx>

#include <ctime>
#include <memory>
#include <vector>

namespace code
{
namespace
{
/// "name", and where it is, of a project's URL.  The project is the folder its
/// format says it is, not necessarily the file the URL names.
void NameAndLocation(const OUString& rUrl, OUString& rName, OUString& rLocation)
{
    OUString aRoot = rUrl;
    try
    {
        const auto xReader = css::code::project::theProjectFormatRegistry::get(
                                 comphelper::getProcessComponentContext())->findReader(rUrl);
        if (xReader.is())
            aRoot = xReader->getProjectRoot(rUrl);
    }
    catch (const css::uno::Exception&)
    {
    }
    INetURLObject aUrl(aRoot);
    aUrl.removeFinalSlash();
    rName = aUrl.GetLastName(INetURLObject::DecodeMechanism::WithCharset);
    aUrl.removeSegment();
    aUrl.removeFinalSlash();
    const OUString aDirectoryUrl = aUrl.GetMainURL(INetURLObject::DecodeMechanism::NONE);
    if (osl::FileBase::getSystemPathFromFileURL(aDirectoryUrl, rLocation) != osl::FileBase::E_None)
        rLocation = aDirectoryUrl;
    if (rName.isEmpty())
        rName = rUrl;
}

enum class Group
{
    Today,
    ThisWeek,
    Older
};

const char* GroupTitle(Group eGroup)
{
    switch (eGroup)
    {
        case Group::Today:
            return "Today";
        case Group::ThisWeek:
            return "This week";
        default:
            return "Older";
    }
}

class StartWindow
{
public:
    StartWindow()
        : m_xBuilder(Application::CreateBuilder(nullptr, u"code/ui/startwindow.ui"_ustr))
        , m_xDialog(m_xBuilder->weld_dialog(u"StartWindow"_ustr))
        , m_xFilter(m_xBuilder->weld_entry(u"filter"_ustr))
        , m_xRecent(m_xBuilder->weld_tree_view(u"recent"_ustr))
        , m_xClone(m_xBuilder->weld_button(u"clone"_ustr))
        , m_xOpenProject(m_xBuilder->weld_button(u"openproject"_ustr))
        , m_xOpenFolder(m_xBuilder->weld_button(u"openfolder"_ustr))
        , m_xNewProject(m_xBuilder->weld_button(u"newproject"_ustr))
        , m_xContinue(m_xBuilder->weld_link_button(u"continue"_ustr))
        , m_aEntries(RecentProjects::GetEntries())
    {
        // the two that need services Code does not have yet
        m_xClone->set_sensitive(false);
        m_xNewProject->set_sensitive(false);

        m_xFilter->connect_changed(LINK(this, StartWindow, FilterHdl));
        m_xRecent->connect_item_activated(LINK(this, StartWindow, ActivatedHdl));
        m_xOpenProject->connect_clicked(LINK(this, StartWindow, ButtonHdl));
        m_xOpenFolder->connect_clicked(LINK(this, StartWindow, ButtonHdl));
        m_xContinue->connect_activate_link(LINK(this, StartWindow, ContinueHdl));
        Fill();
        m_xFilter->grab_focus();
    }

    StartChoice Run()
    {
        Settings::RestoreDialog(*m_xDialog, u"start"_ustr);
        m_xDialog->run();
        Settings::SaveDialog(*m_xDialog, u"start"_ustr);
        return m_aChoice;
    }

private:
    DECL_LINK(FilterHdl, weld::TextWidget&, void);
    DECL_LINK(ActivatedHdl, const weld::TreeIter&, bool);
    DECL_LINK(ButtonHdl, weld::Button&, void);
    DECL_LINK(ContinueHdl, weld::LinkButton&, bool);

    void Finish(StartAction eAction, const OUString& rUrl = OUString())
    {
        m_aChoice.eAction = eAction;
        m_aChoice.aUrl = rUrl;
        m_xDialog->response(RET_OK);
    }

    /// the entries the filter lets through, in groups, newest first
    void Fill()
    {
        const OUString aFilter = m_xFilter->get_text().trim();

        // local midnight today; a week is today and the six days before
        const std::time_t nNow = std::time(nullptr);
        std::tm aMidnight = *std::localtime(&nNow);
        aMidnight.tm_hour = aMidnight.tm_min = aMidnight.tm_sec = 0;
        const std::time_t nToday = std::mktime(&aMidnight);
        const std::time_t nWeek = nToday - 6 * 24 * 60 * 60;

        m_xRecent->freeze();
        m_xRecent->clear();
        std::unique_ptr<weld::TreeIter> xHeading;
        // done once the tree is thawed: a frozen one has no model to act on
        std::vector<std::unique_ptr<weld::TreeIter>> aHeadings;
        std::unique_ptr<weld::TreeIter> xFirst;
        for (Group eGroup : { Group::Today, Group::ThisWeek, Group::Older })
        {
            xHeading.reset();
            for (const RecentProjects::Entry& rEntry : m_aEntries)
            {
                const Group eOf = rEntry.nOpened >= nToday ? Group::Today
                                  : rEntry.nOpened >= nWeek ? Group::ThisWeek
                                                            : Group::Older;
                if (eOf != eGroup)
                    continue;
                OUString aName, aLocation;
                NameAndLocation(rEntry.aUrl, aName, aLocation);
                if (!aFilter.isEmpty()
                    && aName.toAsciiLowerCase().indexOf(aFilter.toAsciiLowerCase()) < 0
                    && aLocation.toAsciiLowerCase().indexOf(aFilter.toAsciiLowerCase()) < 0)
                    continue;
                if (!xHeading)
                {
                    xHeading = m_xRecent->make_iterator();
                    const OUString aTitle = OUString::createFromAscii(GroupTitle(eGroup));
                    m_xRecent->insert(nullptr, -1, &aTitle, nullptr, nullptr, nullptr, false,
                                      xHeading.get());
                    m_xRecent->set_text_emphasis(*xHeading, true, 0);
                }
                auto xRow = m_xRecent->make_iterator();
                m_xRecent->insert(xHeading.get(), -1, &aName, &rEntry.aUrl, nullptr, nullptr,
                                  false, xRow.get());
                m_xRecent->set_text(*xRow, aLocation, 1);
                m_xRecent->set_text(*xRow, When(rEntry.nOpened), 2);
                if (!xFirst)
                    xFirst = m_xRecent->make_iterator(xRow.get());
            }
            if (xHeading)
                aHeadings.push_back(std::move(xHeading));
        }
        m_xRecent->thaw();
        for (const auto& rHeading : aHeadings)
            m_xRecent->expand_row(*rHeading);
        if (xFirst)
            m_xRecent->select(*xFirst);
    }

    static OUString When(sal_Int64 nOpened)
    {
        if (nOpened <= 0)
            return OUString();
        const std::time_t nTime = static_cast<std::time_t>(nOpened);
        char aBuffer[32];
        std::strftime(aBuffer, sizeof aBuffer, "%Y-%m-%d %H:%M", std::localtime(&nTime));
        return OUString::createFromAscii(aBuffer);
    }

    std::unique_ptr<weld::Builder> m_xBuilder;
    std::unique_ptr<weld::Dialog> m_xDialog;
    std::unique_ptr<weld::Entry> m_xFilter;
    std::unique_ptr<weld::TreeView> m_xRecent;
    std::unique_ptr<weld::Button> m_xClone;
    std::unique_ptr<weld::Button> m_xOpenProject;
    std::unique_ptr<weld::Button> m_xOpenFolder;
    std::unique_ptr<weld::Button> m_xNewProject;
    std::unique_ptr<weld::LinkButton> m_xContinue;
    std::vector<RecentProjects::Entry> m_aEntries;
    StartChoice m_aChoice;
};

IMPL_LINK_NOARG(StartWindow, FilterHdl, weld::TextWidget&, void) { Fill(); }

IMPL_LINK(StartWindow, ActivatedHdl, const weld::TreeIter&, rIter, bool)
{
    // a heading has no project; double-clicking it only folds it
    const OUString aUrl = m_xRecent->get_id(rIter);
    if (aUrl.isEmpty())
        return false;
    Finish(StartAction::OpenRecent, aUrl);
    return true;
}

IMPL_LINK(StartWindow, ButtonHdl, weld::Button&, rButton, void)
{
    Finish(&rButton == m_xOpenProject.get() ? StartAction::OpenProject : StartAction::OpenFolder);
}

IMPL_LINK_NOARG(StartWindow, ContinueHdl, weld::LinkButton&, bool)
{
    Finish(StartAction::Continue);
    return true; // the link is not followed
}
}

StartChoice RunStartWindow() { return StartWindow().Run(); }
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
