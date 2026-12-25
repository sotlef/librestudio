/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideviewshell.hxx"

#include "guidedocshell.hxx"
#include "guidepanel.hxx"

#include <com/sun/star/ui/dialogs/ExecutableDialogResults.hpp>
#include <com/sun/star/ui/dialogs/FilePicker.hpp>
#include <com/sun/star/ui/dialogs/TemplateDescription.hpp>
#include <com/sun/star/ui/dialogs/XFilePicker3.hpp>
#include <comphelper/processfactory.hxx>
#include <sal/log.hxx>
#include <sfx2/bindings.hxx>
#include <sfx2/dispatch.hxx>
#include <sfx2/objface.hxx>
#include <sfx2/request.hxx>
#include <sfx2/sfxsids.hrc>
#include <sfx2/viewfrm.hxx>
#include <svl/eitem.hxx>
#include <svl/stritem.hxx>
#include <svl/whiter.hxx>
#include <vcl/EnumContext.hxx>
#include <vcl/svapp.hxx>
#include <vcl/syswin.hxx>

#include <guideids.hxx>

extern SFX2_DLLPUBLIC constinit const SfxType0 aSfxVoidItem_Impl;

#ifdef _WIN32
#define SFX_TYPEMAP
#endif
#define ShellClass_guide_Shell
#include <guideslots.hxx>

namespace css = com::sun::star;
using namespace css;

namespace guide
{
Shell* Shell::spInstance = nullptr;

SFX_IMPL_NAMED_VIEWFACTORY(Shell, "Default")
{
    SFX_VIEW_REGISTRATION(DocShell);
}

SFX_IMPL_INTERFACE(guide_Shell, SfxViewShell)

void guide_Shell::InitInterface_Impl() {}

Shell* Shell::Current() { return spInstance; }

Shell::Shell(SfxViewFrame& rFrame, SfxViewShell* /*pOldSh*/)
    : SfxViewShell(rFrame, SfxViewShellFlags::NO_NEWWINDOW)
{
    InitPanels();
    spInstance = this;
    SetContextName(vcl::EnumContext::GetContextName(vcl::EnumContext::Context::Default));
    mxPanel->SetMessageHandler([this](const OUString& rMessage) { SetStatusMessage(rMessage); });
    mxPanel->SetChangedHandler([this] { StateChanged(); });
    StateChanged();
}

Shell::~Shell()
{
    if (spInstance == this)
        spInstance = nullptr;
    if (mxPanel)
    {
        mxPanel->SetChangedHandler(nullptr);
        mxPanel->SetMessageHandler(nullptr);
    }
    SetWindow(nullptr);
    mxPanel.disposeAndClear();
}

void Shell::InitPanels()
{
    vcl::Window& rContentWindow = GetViewFrame().GetWindow();
    mxPanel = VclPtr<GuidePanel>::Create(&rContentWindow);
    mxPanel->Show();
    SetWindow(mxPanel.get());
    mxPanel->SetPosSizePixel(Point(0, 0), rContentWindow.GetOutputSizePixel());
}

void Shell::SetStatusMessage(const OUString& rMessage)
{
    msMessage = rMessage;
    GetViewFrame().GetBindings().Invalidate(SID_GUIDE_STATUS);
}

void Shell::StateChanged()
{
    UpdateWindowTitle();
    auto& rBindings = GetViewFrame().GetBindings();
    rBindings.Invalidate(SID_GUIDE_STATUS);
    rBindings.Invalidate(SID_GUIDE_SAVEPROJECT);
    rBindings.Invalidate(SID_GUIDE_EXPORTHTML);
    rBindings.Invalidate(SID_GUIDE_RENAMETOPIC);
    rBindings.Invalidate(SID_GUIDE_DELETETOPIC);
    rBindings.Invalidate(SID_GUIDE_NEWSUBTOPIC);
}

void Shell::UpdateWindowTitle()
{
    SystemWindow* pWindow = GetViewFrame().GetFrame().GetSystemWindow();
    if (!pWindow)
        return;
    OUString aTitle = mxPanel->ProjectName();
    if (mxPanel->IsModified())
        aTitle = u"*"_ustr + aTitle;
    aTitle += u" - LibreStudio Guide"_ustr;
    if (pWindow->GetText() != aTitle)
        pWindow->SetText(aTitle);
}

void Shell::NewProject()
{
    mxPanel->NewProject();
    msMessage.clear();
    SetStatusMessage(u"New project"_ustr);
}

bool Shell::OpenProject(const OUString& rUrl)
{
    if (!mxPanel->OpenProject(rUrl))
        return false;
    msMessage.clear();
    if (rUrl.lastIndexOf('/') > 0)
        msLastFolder = rUrl.copy(0, rUrl.lastIndexOf('/'));
    SetStatusMessage(u"Project opened"_ustr);
    return true;
}

std::vector<OUString> Shell::PickOpenFiles()
{
    std::vector<OUString> aFiles;
    try
    {
        auto xPicker = ui::dialogs::FilePicker::createWithMode(
            comphelper::getProcessComponentContext(),
            ui::dialogs::TemplateDescription::FILEOPEN_SIMPLE);
        xPicker->setTitle(u"Open Project"_ustr);
        if (!msLastFolder.isEmpty())
            xPicker->setDisplayDirectory(msLastFolder);
        xPicker->appendFilter(u"LibreStudio Guide projects"_ustr, u"*.lsguide"_ustr);
        xPicker->appendFilter(u"All files"_ustr, u"*"_ustr);
        if (xPicker->execute() != ui::dialogs::ExecutableDialogResults::OK)
            return aFiles;
        for (const OUString& rUrl : xPicker->getSelectedFiles())
            aFiles.push_back(rUrl);
    }
    catch (const uno::Exception& rException)
    {
        SetStatusMessage(u"Cannot ask for a file: "_ustr + rException.Message);
    }
    return aFiles;
}

OUString Shell::PickSaveName(const OUString& rTitle, const OUString& rDefaultName)
{
    try
    {
        auto xPicker = ui::dialogs::FilePicker::createWithMode(
            comphelper::getProcessComponentContext(),
            ui::dialogs::TemplateDescription::FILESAVE_SIMPLE);
        xPicker->setTitle(rTitle);
        if (!msLastFolder.isEmpty())
            xPicker->setDisplayDirectory(msLastFolder);
        xPicker->setDefaultName(rDefaultName);
        if (xPicker->execute() != ui::dialogs::ExecutableDialogResults::OK)
            return OUString();
        const uno::Sequence<OUString> aFiles = xPicker->getSelectedFiles();
        if (!aFiles.hasElements())
            return OUString();
        OUString aUrl = aFiles[0];
        if (aUrl.lastIndexOf('/') > 0)
            msLastFolder = aUrl.copy(0, aUrl.lastIndexOf('/'));
        return aUrl;
    }
    catch (const uno::Exception& rException)
    {
        SetStatusMessage(u"Cannot ask for a file name: "_ustr + rException.Message);
    }
    return OUString();
}

OUString Shell::PickExportIndex()
{
    try
    {
        auto xPicker = ui::dialogs::FilePicker::createWithMode(
            comphelper::getProcessComponentContext(),
            ui::dialogs::TemplateDescription::FILESAVE_SIMPLE);
        xPicker->setTitle(u"Export HTML"_ustr);
        if (!msLastFolder.isEmpty())
            xPicker->setDisplayDirectory(msLastFolder);
        xPicker->setDefaultName(u"index.html"_ustr);
        if (xPicker->execute() != ui::dialogs::ExecutableDialogResults::OK)
            return OUString();
        const uno::Sequence<OUString> aFiles = xPicker->getSelectedFiles();
        if (!aFiles.hasElements())
            return OUString();
        return aFiles[0];
    }
    catch (const uno::Exception& rException)
    {
        SetStatusMessage(u"Cannot ask for a file name: "_ustr + rException.Message);
    }
    return OUString();
}

void Shell::Execute(SfxRequest& rReq)
{
    switch (rReq.GetSlot())
    {
        case SID_GUIDE_NEWPROJECT:
            NewProject();
            break;
        case SID_GUIDE_OPENPROJECT:
        {
            const std::vector<OUString> aFiles = PickOpenFiles();
            if (!aFiles.empty())
                OpenProject(aFiles.front());
            break;
        }
        case SID_GUIDE_SAVEPROJECT:
        {
            if (!mxPanel->HasProjectFile())
            {
                const OUString aUrl = PickSaveName(u"Save Project"_ustr, u"Project.lsguide"_ustr);
                if (aUrl.isEmpty() || !mxPanel->SaveProject(aUrl))
                    break;
            }
            else if (!mxPanel->SaveProject(mxPanel->ProjectUrl()))
                break;
            SetStatusMessage(u"Project saved"_ustr);
            StateChanged();
            break;
        }
        case SID_GUIDE_SAVEPROJECTAS:
        {
            const OUString aUrl = PickSaveName(u"Save Project As"_ustr,
                                               mxPanel->HasProjectFile()
                                                   ? mxPanel->ProjectName()
                                                   : u"Project.lsguide"_ustr);
            if (!aUrl.isEmpty() && mxPanel->SaveProject(aUrl))
            {
                SetStatusMessage(u"Project saved"_ustr);
                StateChanged();
            }
            break;
        }
        case SID_GUIDE_EXPORTHTML:
        {
            const OUString aUrl = PickExportIndex();
            if (!aUrl.isEmpty())
            {
                OUString aError;
                if (mxPanel->ExportHtml(aUrl, aError))
                    SetStatusMessage(u"HTML exported"_ustr);
                else
                    SetStatusMessage(aError);
            }
            break;
        }
        case SID_GUIDE_NEWTOPIC:
            mxPanel->AddTopic(false);
            SetStatusMessage(u"Topic added"_ustr);
            break;
        case SID_GUIDE_NEWSUBTOPIC:
            mxPanel->AddTopic(true);
            SetStatusMessage(u"Subtopic added"_ustr);
            break;
        case SID_GUIDE_RENAMETOPIC:
            mxPanel->RequestRenameTopic();
            break;
        case SID_GUIDE_DELETETOPIC:
            mxPanel->DeleteTopic();
            SetStatusMessage(u"Topic deleted"_ustr);
            break;
        case SID_GUIDE_BOLD:
            mxPanel->ToggleBold();
            break;
        case SID_GUIDE_ITALIC:
            mxPanel->ToggleItalic();
            break;
        case SID_GUIDE_UNDERLINE:
            mxPanel->ToggleUnderline();
            break;
        case SID_GUIDE_NORMAL:
            mxPanel->ApplyHeading(0);
            break;
        case SID_GUIDE_HEADING1:
            mxPanel->ApplyHeading(1);
            break;
        case SID_GUIDE_HEADING2:
            mxPanel->ApplyHeading(2);
            break;
        case SID_GUIDE_UNDO:
            mxPanel->UndoEdit();
            break;
        case SID_GUIDE_REDO:
            mxPanel->RedoEdit();
            break;
        case SID_GUIDE_CUT:
            mxPanel->CutSelection();
            break;
        case SID_GUIDE_COPY:
            mxPanel->CopySelection();
            break;
        case SID_GUIDE_PASTE:
            mxPanel->PasteSelection();
            break;
        case SID_GUIDE_SELECTALL:
            mxPanel->SelectAllText();
            break;
        default:
            break;
    }
}

void Shell::GetState(SfxItemSet& rSet)
{
    SfxWhichIter aIter(rSet);
    for (sal_uInt16 nWhich = aIter.FirstWhich(); nWhich; nWhich = aIter.NextWhich())
    {
        switch (nWhich)
        {
            case SID_GUIDE_STATUS:
                rSet.Put(SfxStringItem(nWhich, msMessage.isEmpty() ? u"Ready"_ustr : msMessage));
                break;
            case SID_GUIDE_SAVEPROJECT:
            case SID_GUIDE_EXPORTHTML:
            case SID_GUIDE_DELETETOPIC:
            case SID_GUIDE_RENAMETOPIC:
            case SID_GUIDE_NEWSUBTOPIC:
                if (!mxPanel->HasCurrentTopic())
                    rSet.DisableItem(nWhich);
                break;
            default:
                break;
        }
    }
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
