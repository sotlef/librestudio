/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "solutionpanel.hxx"
#include "../settings.hxx"

#include <com/sun/star/code/project/ItemKind.hpp>
#include <com/sun/star/code/project/XProjectFiles.hpp>
#include <com/sun/star/code/project/XProjectTarget.hpp>
#include <com/sun/star/code/project/XProjectTargets.hpp>
#include <comphelper/sequence.hxx>
#include <cppuhelper/implbase.hxx>
#include <comphelper/processfactory.hxx>
#include <sal/log.hxx>
#include <vcl/svapp.hxx>
#include "projectpropertiesdialog.hxx"
#include <startuptarget.hxx>

#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Menu.hxx>
#include <vcl/weld/Widget.hxx>
#include <com/sun/star/code/build/XBuildController.hpp>
#include <com/sun/star/code/build/XBuildable.hpp>
#include <com/sun/star/code/build/XCompilable.hpp>
#include <com/sun/star/code/build/theBuildController.hpp>
#include <com/sun/star/code/document/XDocumentManager.hpp>
#include <com/sun/star/code/document/theDocumentManager.hpp>
#include <com/sun/star/code/core/theCode.hpp>
#include <com/sun/star/code/frontend/XEditorHost.hpp>
#include <com/sun/star/code/frontend/XWorkbench.hpp>
#include <com/sun/star/code/project/XProjectManager.hpp>
#include <com/sun/star/code/project/XProjectProperties.hpp>
#include <com/sun/star/code/project/theProjectManager.hpp>
#include <com/sun/star/code/vcs/XRepository.hpp>
#include <com/sun/star/code/vcs/XVcsManager.hpp>
#include <com/sun/star/code/vcs/theVcsManager.hpp>
#include <com/sun/star/code/vcs/git/ChangeKind.hpp>
#include <com/sun/star/code/vcs/git/FileChange.hpp>
#include <com/sun/star/code/vcs/git/XGitWorkingCopy.hpp>
#include <com/sun/star/code/search/FindOptions.hpp>
#include <com/sun/star/code/search/FindScope.hpp>
#include <com/sun/star/system/SystemShellExecute.hpp>
#include <com/sun/star/system/SystemShellExecuteFlags.hpp>
#include <osl/file.hxx>
#include <sfx2/dispatch.hxx>
#include <sfx2/frame.hxx>
#include <sfx2/viewfrm.hxx>
#include <svl/poolitem.hxx>
#include <svl/itemset.hxx>
#include <svl/stritem.hxx>
#include <tools/urlobj.hxx>
#include <vcl/unohelp2.hxx>
#include <vcl/vclenum.hxx>
#include <vcl/weld/MessageDialog.hxx>
#include "../../inc/codeids.hxx"
#include <set>
#include <vector>

using namespace css;
using namespace css::code::project;

namespace code::sidebar
{

namespace
{
// The solution: the one row above a project's targets.  It is the panel's own
// notion (a project says what its targets are, not that they sit in a
// solution), so it is made here, from the targets, rather than by the project.
// The directory a project's URL stands for, with the closing "/".
OUString ProjectDirectoryUrl(const uno::Reference<XProject>& xProject)
{
    OUString aRoot = xProject->getUrl();
    osl::DirectoryItem aItem;
    osl::FileStatus aStatus(osl_FileStatus_Mask_Type);
    if (osl::DirectoryItem::get(aRoot, aItem) == osl::FileBase::E_None
        && aItem.getFileStatus(aStatus) == osl::FileBase::E_None
        && aStatus.getFileType() != osl::FileStatus::Directory)
    {
        const sal_Int32 nSlash = aRoot.lastIndexOf('/');
        if (nSlash > 0)
            aRoot = aRoot.copy(0, nSlash);
    }
    return aRoot.endsWith("/") ? aRoot : aRoot + "/";
}

// The project that holds a target or an item of a target: found among the open
// projects' targets (an item does not name its project), else by the item's URL
// lying under the project's directory.
uno::Reference<XProject> ProjectOf(const uno::Reference<uno::XComponentContext>& xContext,
                                   const uno::Reference<XProjectItem>& xItem)
{
    try
    {
        const OUString aUrl = xItem->getUrl();
        uno::Reference<XProject> xBest;
        sal_Int32 nBest = -1;
        for (const auto& xProject : theProjectManager::get(xContext)->getOpenProjects())
        {
            if (const uno::Reference<XProjectTargets> xTargets{ xProject, uno::UNO_QUERY })
                for (const auto& rTarget : xTargets->getTargets())
                    if (rTarget == xItem)
                        return xProject;
            const OUString aRoot = ProjectDirectoryUrl(xProject);
            if (!aUrl.isEmpty() && aUrl.startsWith(aRoot) && aRoot.getLength() > nBest)
            {
                xBest = xProject;
                nBest = aRoot.getLength();
            }
        }
        return xBest;
    }
    catch (const uno::Exception&)
    {
        return {};
    }
}

OUString SystemPathOf(const OUString& rUrl)
{
    OUString aPath;
    return osl::FileBase::getSystemPathFromFileURL(rUrl, aPath) == osl::FileBase::E_None ? aPath : rUrl;
}

bool IsDirectoryUrl(const OUString& rUrl)
{
    osl::DirectoryItem aItem;
    osl::FileStatus aStatus(osl_FileStatus_Mask_Type);
    return osl::DirectoryItem::get(rUrl, aItem) == osl::FileBase::E_None
           && aItem.getFileStatus(aStatus) == osl::FileBase::E_None
           && aStatus.getFileType() == osl::FileStatus::Directory;
}

// The working copy that holds rUrl, with the path git knows the file by.
struct GitFile
{
    uno::Reference<css::code::vcs::git::XGitWorkingCopy> xWorking;
    OUString aPath; // relative to the top of the working copy, with "/"
    bool bChanged = false;
    bool bStaged = false;
    bool bUnstaged = false;
    bool bUntracked = false;
};

GitFile GitFileOf(const uno::Reference<uno::XComponentContext>& xContext, const OUString& rUrl)
{
    GitFile aFile;
    if (rUrl.isEmpty())
        return aFile;
    try
    {
        const auto xRepository = css::code::vcs::theVcsManager::get(xContext)->getRepository(rUrl);
        if (!xRepository.is())
            return aFile;
        aFile.xWorking.set(xRepository, uno::UNO_QUERY);
        if (!aFile.xWorking.is())
            return aFile;
        OUString aRoot = xRepository->getRootUrl();
        if (!aRoot.endsWith("/"))
            aRoot += "/";
        if (!rUrl.startsWith(aRoot))
        {
            aFile.xWorking.clear();
            return aFile;
        }
        aFile.aPath = rUrl.copy(aRoot.getLength());
        for (const auto& rChange : aFile.xWorking->getChanges())
            if (rChange.Path == aFile.aPath)
            {
                aFile.bChanged = true;
                aFile.bStaged = rChange.HasStaged;
                aFile.bUnstaged = rChange.HasUnstaged;
                aFile.bUntracked = rChange.HasUnstaged && !rChange.HasStaged
                                   && rChange.Unstaged == css::code::vcs::git::ChangeKind_UNTRACKED;
                break;
            }
    }
    catch (const uno::Exception&)
    {
        aFile.xWorking.clear();
    }
    return aFile;
}

class SolutionItem final : public cppu::WeakImplHelper<XProjectItem>
{
public:
    SolutionItem(OUString aName, uno::Reference<XProject> xProject, const uno::Sequence<uno::Reference<XProjectTarget>>& rTargets)
        : m_aName(std::move(aName))
        , m_xProject(std::move(xProject))
    {
        for (const auto& xTarget : rTargets)
            m_aChildren.push_back(uno::Reference<XProjectItem>(xTarget, uno::UNO_QUERY));
    }

    /// the solution is built by building its project
    const uno::Reference<XProject>& GetProject() const { return m_xProject; }

    OUString SAL_CALL getName() override { return m_aName; }
    ItemKind SAL_CALL getKind() override { return ItemKind_FOLDER; }
    OUString SAL_CALL getUrl() override { return {}; }
    uno::Reference<XProjectItem> SAL_CALL getParent() override { return {}; }
    uno::Sequence<uno::Reference<XProjectItem>> SAL_CALL getChildren() override
    {
        return comphelper::containerToSequence(m_aChildren);
    }

private:
    const OUString m_aName;
    const uno::Reference<XProject> m_xProject;
    std::vector<uno::Reference<XProjectItem>> m_aChildren;
};
}

SolutionPanel::SolutionPanel(weld::Widget* pParent, uno::Reference<ui::XSidebar> xSidebar)
    : ProjectTreePanel(pParent, u"SolutionPanel"_ustr, u"code/ui/solutionpanel.ui"_ustr, std::move(xSidebar))
{
    // The startup target is shown in bold.  Only the solution row has targets
    // for children, and its project is asked once per expansion.
    maEmphasisOf = [](const uno::Reference<XProjectItem>& xParent)
    {
        std::set<OUString> aNames;
        if (const SolutionItem* pSolution = dynamic_cast<SolutionItem*>(xParent.get()))
            if (auto xStartup = ::code::startup::ResolveStartupTarget(comphelper::getProcessComponentContext(),
                                                                    pSolution->GetProject()))
                aNames.insert(xStartup->getName());
        return aNames;
    };
    Start();
}

uno::Reference<XProjectItem> SolutionPanel::RootOf(const uno::Reference<XProject>& xProject)
{
    // the project's targets, once it has any (a configured CMake project) ...
    if (uno::Reference<XProjectTargets> xTargets{ xProject, uno::UNO_QUERY })
    {
        const uno::Sequence<uno::Reference<XProjectTarget>> aTargets = xTargets->getTargets();
        if (aTargets.hasElements())
            return new SolutionItem(xProject->getName(), xProject, aTargets);
    }
    // ... otherwise the directory tree
    if (uno::Reference<XProjectFiles> xFiles{ xProject, uno::UNO_QUERY })
        return xFiles->getRootItem();
    return {};
}

bool SolutionPanel::ShowContextMenu(const uno::Reference<XProjectItem>& xItem, weld::Widget& rParent,
                                    const tools::Rectangle& rArea)
{
    const uno::Reference<uno::XComponentContext> xContext = comphelper::getProcessComponentContext();
    // what an item can do is what it can be asked for: no interface, no command
    const SolutionItem* pSolution = dynamic_cast<SolutionItem*>(xItem.get());
    const uno::Reference<css::code::build::XBuildable> xBuildable(pSolution ? uno::Reference<uno::XInterface>(pSolution->GetProject())
                                                                            : uno::Reference<uno::XInterface>(xItem),
                                                                  uno::UNO_QUERY);
    const uno::Reference<css::code::build::XCompilable> xCompilable(xItem, uno::UNO_QUERY);
    const bool bFile = xItem->getKind() == ItemKind_FILE;
    // the solution row stands for its project, whose properties it shows
    const uno::Reference<XProjectProperties> xProperties(pSolution ? uno::Reference<uno::XInterface>(pSolution->GetProject())
                                                                   : uno::Reference<uno::XInterface>(xItem),
                                                         uno::UNO_QUERY);
    // The project a target belongs to: a target does not name its project, so
    // it is found among the open projects' targets.  A target that is already
    // the startup target gets no command: the menu offers only what does something.
    uno::Reference<XProject> xStartupProject;
    OUString aStartupName;
    if (const uno::Reference<XProjectTarget> xTarget(xItem, uno::UNO_QUERY);
        xTarget.is() && xItem->getKind() == ItemKind_TARGET && ::code::startup::IsLaunchable(xTarget))
    {
        try
        {
            for (const auto& xProject : theProjectManager::get(xContext)->getOpenProjects())
            {
                const uno::Reference<XProjectTargets> xTargets(xProject, uno::UNO_QUERY);
                if (!xTargets.is())
                    continue;
                for (const auto& rTarget : xTargets->getTargets())
                    if (rTarget == xTarget)
                        xStartupProject = xProject;
                if (xStartupProject.is())
                {
                    const auto xResolved = ::code::startup::ResolveStartupTarget(xContext, xStartupProject);
                    if (xResolved.is() && xResolved->getName() == xTarget->getName())
                        xStartupProject.clear();
                    break;
                }
            }
        }
        catch (const uno::Exception&)
        {
            xStartupProject.clear();
        }
        aStartupName = xTarget->getName();
    }
    // a launchable target can be run from here (not only the startup target)
    const uno::Reference<XProjectTarget> xRunnable = [&]() -> uno::Reference<XProjectTarget>
    {
        const uno::Reference<XProjectTarget> xTarget(xItem, uno::UNO_QUERY);
        return xTarget.is() && xItem->getKind() == ItemKind_TARGET && ::code::startup::IsLaunchable(xTarget)
                   ? xTarget : uno::Reference<XProjectTarget>();
    }();
    const bool bTarget = xItem->getKind() == ItemKind_TARGET;
    const bool bFolder = !pSolution && xItem->getKind() == ItemKind_FOLDER && !xItem->getUrl().isEmpty();
    // the item's place on disk, where it has one (a target or a group is no file)
    const OUString aItemUrl = (bFile || bFolder) ? xItem->getUrl() : OUString();
    const uno::Reference<XProject> xOwner = pSolution ? pSolution->GetProject()
                                                      : (xRunnable.is() || bTarget || bFile || bFolder
                                                             ? ProjectOf(xContext, xItem)
                                                             : uno::Reference<XProject>());
    const GitFile aGit = bFile ? GitFileOf(xContext, aItemUrl) : GitFile();
    if (!xBuildable.is() && !xCompilable.is() && !bFile && !xProperties.is() && !xStartupProject.is()
        && !xRunnable.is() && !xOwner.is())
        return false;

    std::unique_ptr<weld::Builder> xBuilder(Application::CreateBuilder(&rParent, u"code/ui/solutionpanel.ui"_ustr));
    std::unique_ptr<weld::Menu> xMenu = xBuilder->weld_menu(u"itemmenu"_ustr);
    const bool bBuilding = [&]
    {
        try
        {
            return css::code::build::theBuildController::get(xContext)->getRunningBuild().is();
        }
        catch (const uno::Exception&)
        {
            return false;
        }
    }();
    // weld::Menu::remove of an item that is gone already is a crash, and several
    // of the rules below take the same separator or item out
    std::set<OUString> aRemoved;
    auto RemoveOnce = [&](const OUString& rIdent)
    {
        if (aRemoved.insert(rIdent).second)
            xMenu->remove(rIdent);
    };
    // one build at a time: while one runs, the commands that start one are off
    if (!bFile)
        RemoveOnce(u"open"_ustr);
    if (!bFile || !xCompilable.is())
        RemoveOnce(u"compile"_ustr);
    if (!bFile || !xCompilable.is())
        RemoveOnce(u"filesep"_ustr);
    if (!xBuildable.is())
        for (const OUString& rIdent : { u"build"_ustr, u"rebuild"_ustr, u"clean"_ustr })
            RemoveOnce(rIdent);
    else if (bBuilding)
        for (const OUString& rIdent : { u"build"_ustr, u"rebuild"_ustr, u"clean"_ustr })
            xMenu->set_sensitive(rIdent, false);
    if (xCompilable.is() && bBuilding)
        xMenu->set_sensitive(u"compile"_ustr, false);
    if (!xStartupProject.is())
    {
        RemoveOnce(u"setstartup"_ustr);
        RemoveOnce(u"startupsep"_ustr);
    }
    // Start Debugging / Start Without Debugging: any launchable target, not only the startup one
    if (!xRunnable.is() || !xOwner.is())
    {
        RemoveOnce(u"startdebugging"_ustr);
        RemoveOnce(u"startwithout"_ustr);
    }
    else if (bBuilding)
    {
        xMenu->set_sensitive(u"startdebugging"_ustr, false);
        xMenu->set_sensitive(u"startwithout"_ustr, false);
    }
    if (!xRunnable.is() && !xStartupProject.is())
        RemoveOnce(u"startupsep"_ustr);
    // Git: only a file that git knows of, and only what applies to its state
    if (!aGit.xWorking.is())
    {
        for (const OUString& rIdent : { u"gitstage"_ustr, u"gitunstage"_ustr, u"gitdiscard"_ustr, u"gitsep"_ustr })
            RemoveOnce(rIdent);
    }
    else
    {
        if (!aGit.bUnstaged)
            RemoveOnce(u"gitstage"_ustr);
        if (!aGit.bStaged)
            RemoveOnce(u"gitunstage"_ustr);
        if (!aGit.bChanged)
            RemoveOnce(u"gitdiscard"_ustr);
        if (!aGit.bUnstaged && !aGit.bStaged)
            RemoveOnce(u"gitsep"_ustr);
    }
    if (!bFolder && !(pSolution && xOwner.is()) && !(bTarget && xOwner.is()))
    {
        RemoveOnce(u"findinfolder"_ustr);
        RemoveOnce(u"findsep"_ustr);
    }
    if (bTarget || bFolder || bFile || pSolution)
    {
        if (aItemUrl.isEmpty())
        {
            RemoveOnce(u"openfolder"_ustr);
            RemoveOnce(u"copyrelpath"_ustr);
        }
    }
    if (aItemUrl.isEmpty() && !pSolution)
    {
        RemoveOnce(u"openfolder"_ustr);
        RemoveOnce(u"copypath"_ustr);
        RemoveOnce(u"copyrelpath"_ustr);
        RemoveOnce(u"pathsep"_ustr);
    }
    else if (pSolution)
    {
        // the solution row has no path of its own: its project's directory
        RemoveOnce(u"copyrelpath"_ustr);
    }
    if (!pSolution || !xOwner.is())
    {
        RemoveOnce(u"closeproject"_ustr);
        RemoveOnce(u"closesep"_ustr);
    }
    // the Debugging page is the target's: no target, no shortcut to it
    if (!xRunnable.is() || !xProperties.is())
        RemoveOnce(u"debugsettings"_ustr);
    if (!xProperties.is())
    {
        RemoveOnce(u"properties"_ustr);
        RemoveOnce(u"propertiessep"_ustr);
    }

    const OUString aCommand = xMenu->popup_at_rect(&rParent, rArea);
    if (aCommand.isEmpty())
        return true;
    try
    {
        if (aCommand == "properties")
        {
            const OUString aName = pSolution ? pSolution->GetProject()->getName() : xItem->getName();
            RunProjectPropertiesDialog(&rParent, aName + " Properties", xProperties);
            return true;
        }
        if (aCommand == "debugsettings")
        {
            RunProjectPropertiesDialog(&rParent, xItem->getName() + " Properties", xProperties,
                                       u"Debugging"_ustr);
            return true;
        }
        if (aCommand == "startdebugging" || aCommand == "startwithout")
        {
            if (SfxViewFrame* pFrame = SfxViewFrame::Current())
            {
                const SfxStringItem aProject(SID_CODE_ARG_PROJECTURL, xOwner->getUrl());
                const SfxStringItem aTarget(SID_CODE_ARG_TARGETNAME, xItem->getName());
                pFrame->GetDispatcher()->ExecuteList(
                    aCommand == "startdebugging" ? SID_CODE_START_DEBUGGING : SID_CODE_START_WITHOUT_DEBUGGING,
                    SfxCallMode::ASYNCHRON, { &aProject, &aTarget });
            }
            return true;
        }
        if (aCommand == "gitstage" || aCommand == "gitunstage" || aCommand == "gitdiscard")
        {
            const uno::Sequence<OUString> aPaths{ aGit.aPath };
            if (aCommand == "gitdiscard")
            {
                if (Settings::GetBehavior().bConfirmDiscard)
                {
                    std::unique_ptr<weld::MessageDialog> xBox(Application::CreateMessageDialog(
                        &rParent, VclMessageType::Question, VclButtonsType::YesNo,
                        (aGit.bUntracked ? u"Delete "_ustr : u"Discard the changes to "_ustr)
                            + aGit.aPath + u"? This cannot be undone."_ustr));
                    xBox->set_default_response(RET_NO);
                    if (xBox->run() != RET_YES)
                        return true;
                }
                aGit.xWorking->rollback(aPaths);
            }
            else if (aCommand == "gitstage")
                aGit.xWorking->stage(aPaths);
            else
                aGit.xWorking->unstage(aPaths);
            return true;
        }
        if (aCommand == "findinfolder")
        {
            css::code::search::FindOptions aOptions;
            aOptions.IncludeSubfolders = true;
            aOptions.FileTypes = u"*.*"_ustr;
            if (!aItemUrl.isEmpty() && bFolder)
            {
                aOptions.Scope = css::code::search::FindScope_DIRECTORY;
                aOptions.Directory = aItemUrl;
            }
            else
            {
                // a project or one of its targets: the project's files
                aOptions.Scope = css::code::search::FindScope_DIRECTORY;
                aOptions.Directory = ProjectDirectoryUrl(xOwner);
            }
            if (SfxViewFrame* pFrame = SfxViewFrame::Current())
            {
                const SfxUnoAnyItem aItem(SID_CODE_ARG_FINDOPTIONS, uno::Any(aOptions));
                pFrame->GetDispatcher()->ExecuteList(SID_CODE_MODIFYFIND, SfxCallMode::ASYNCHRON, { &aItem });
            }
            return true;
        }
        if (aCommand == "openfolder")
        {
            // a file: the folder it is in; a folder: itself
            OUString aFolder = pSolution ? ProjectDirectoryUrl(xOwner) : aItemUrl;
            if (!IsDirectoryUrl(aFolder))
            {
                const sal_Int32 nSlash = aFolder.lastIndexOf('/');
                if (nSlash > 0)
                    aFolder = aFolder.copy(0, nSlash);
            }
            uno::Reference<css::system::XSystemShellExecute> xShell
                = css::system::SystemShellExecute::create(xContext);
            xShell->execute(aFolder, OUString(), css::system::SystemShellExecuteFlags::URIS_ONLY);
            return true;
        }
        if (aCommand == "copypath" || aCommand == "copyrelpath")
        {
            const OUString aUrl = pSolution ? ProjectDirectoryUrl(xOwner) : aItemUrl;
            OUString aText = SystemPathOf(aUrl);
            if (aCommand == "copyrelpath" && xOwner.is())
            {
                const OUString aRoot = ProjectDirectoryUrl(xOwner);
                if (aUrl.startsWith(aRoot))
                    aText = aUrl.copy(aRoot.getLength());
            }
            // no trailing separator on a folder
            if (aText.getLength() > 1 && (aText.endsWith("/") || aText.endsWith("\\")))
                aText = aText.copy(0, aText.getLength() - 1);
            vcl::unohelper::TextDataObject::CopyStringTo(aText, rParent.get_clipboard());
            return true;
        }
        if (aCommand == "closeproject")
        {
            theProjectManager::get(xContext)->closeProject(xOwner->getUrl());
            return true;
        }
        if (aCommand == "setstartup")
        {
            theProjectManager::get(xContext)->setStartupTarget(xStartupProject->getUrl(), aStartupName);
            return true;
        }
        if (aCommand == "open")
        {
            uno::Reference<css::code::frontend::XWorkbench> xWorkbench
                = css::code::core::theCode::get(xContext)->getWorkbench();
            if (xWorkbench.is() && xWorkbench->getEditorHost().is())
                xWorkbench->getEditorHost()->openDocument(xItem->getUrl());
            return true;
        }
        // what is on disk is what gets built
        if (Settings::GetBehavior().bSaveBeforeBuild)
            css::code::document::theDocumentManager::get(xContext)->saveAll();
        auto xBuild = css::code::build::theBuildController::get(xContext);
        if (aCommand == "rebuild")
            xBuild->rebuild(xBuildable);
        else if (aCommand == "clean")
            xBuild->clean(xBuildable);
        else if (aCommand == "compile")
            xBuild->compile(xCompilable);
        else
            xBuild->build(xBuildable);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "menu command failed: " << rException.Message);
    }
    return true;
}

OUString SolutionPanel::EmptyText() const { return u"No project open (File > Open > Project)"_ustr; }

OUString SolutionPanel::LabelOf(const uno::Reference<XProject>& xProject, const uno::Reference<XProjectItem>& xRoot) const
{
    // the directory tree's root is the project itself; the solution row says what it is
    return dynamic_cast<SolutionItem*>(xRoot.get()) ? "Solution '" + xProject->getName() + "'" : xProject->getName();
}

} // namespace code::sidebar

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
