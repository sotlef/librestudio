/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideviewshell.hxx"

#include "guidedialogs.hxx"
#include "guidedocshell.hxx"
#include "guideeditor.hxx"
#include "guidepanel.hxx"
#include "settings.hxx"

#include <com/sun/star/ui/dialogs/ExecutableDialogResults.hpp>
#include <com/sun/star/ui/dialogs/FilePicker.hpp>
#include <com/sun/star/ui/dialogs/FolderPicker.hpp>
#include <com/sun/star/ui/dialogs/TemplateDescription.hpp>
#include <com/sun/star/ui/dialogs/XFilePicker3.hpp>
#include <comphelper/processfactory.hxx>
#include <rtl/ustrbuf.hxx>
#include <sal/log.hxx>
#include <sfx2/bindings.hxx>
#include <sfx2/childwin.hxx>
#include <sfx2/dispatch.hxx>
#include <sfx2/objface.hxx>
#include <sfx2/objsh.hxx>
#include <sfx2/request.hxx>
#include <sfx2/sfxsids.hrc>
#include <sfx2/sidebar/SidebarChildWindow.hxx>
#include <sfx2/viewfrm.hxx>
#include <svl/eitem.hxx>
#include <svl/stritem.hxx>
#include <svl/whiter.hxx>
#include <vcl/EnumContext.hxx>
#include <vcl/svapp.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Menu.hxx>
#include <vcl/weld/Widget.hxx>
#include <vcl/syswin.hxx>
#include <vcl/vclenum.hxx>
#include <vcl/weld/MessageDialog.hxx>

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

void guide_Shell::InitInterface_Impl()
{
    GetStaticInterface()->RegisterChildWindow(
        sfx2::sidebar::SidebarChildWindow::GetChildWindowId());
}

Shell* Shell::Current() { return spInstance; }

Shell::Shell(SfxViewFrame& rFrame, SfxViewShell* /*pOldSh*/)
    : SfxViewShell(rFrame, SfxViewShellFlags::NO_NEWWINDOW)
{
    InitPanels();
    spInstance = this;
    SetContextName(vcl::EnumContext::GetContextName(vcl::EnumContext::Context::Default));
    mxPanel->SetMessageHandler([this](const OUString& rMessage) { SetStatusMessage(rMessage); });
    mxPanel->SetChangedHandler([this] { StateChanged(); });
    mxPanel->SetFormatChangedHandler([this] { InvalidateFormatState(); });
    mxPanel->SetExternalLinkHandler([this](const OUString& rUrl)
                                    {
                                        SfxStringItem aStrItem(SID_FILE_NAME, rUrl);
                                        SfxBoolItem aBrowseItem(SID_BROWSE, true);
                                        GetViewFrame().GetDispatcher()->ExecuteList(
                                            SID_OPENDOC, SfxCallMode::ASYNCHRON,
                                            { &aStrItem, &aBrowseItem });
                                    });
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
        mxPanel->SetFormatChangedHandler(nullptr);
        mxPanel->SetExternalLinkHandler(nullptr);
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

void Shell::InvalidateFormatState()
{
    if (!mxPanel)
        return;
    auto& rBindings = GetViewFrame().GetBindings();
    for (sal_uInt16 nSlot : { sal_uInt16(SID_GUIDE_BOLD), sal_uInt16(SID_GUIDE_ITALIC),
                              sal_uInt16(SID_GUIDE_UNDERLINE),
                              sal_uInt16(SID_GUIDE_STRIKETHROUGH),
                              sal_uInt16(SID_GUIDE_SUPERSCRIPT),
                              sal_uInt16(SID_GUIDE_SUBSCRIPT), sal_uInt16(SID_GUIDE_NORMAL),
                              sal_uInt16(SID_GUIDE_HEADING1), sal_uInt16(SID_GUIDE_HEADING2),
                              sal_uInt16(SID_GUIDE_HEADING3), sal_uInt16(SID_GUIDE_QUOTE),
                              sal_uInt16(SID_GUIDE_CODE), sal_uInt16(SID_GUIDE_ALIGNLEFT),
                              sal_uInt16(SID_GUIDE_ALIGNCENTER),
                              sal_uInt16(SID_GUIDE_ALIGNRIGHT),
                              sal_uInt16(SID_GUIDE_ALIGNJUSTIFY),
                              sal_uInt16(SID_GUIDE_BULLETLIST),
                              sal_uInt16(SID_GUIDE_NUMBEREDLIST),
                              sal_uInt16(SID_GUIDE_HORIZONTALRULE), sal_uInt16(SID_GUIDE_FIND),
                              sal_uInt16(SID_GUIDE_FINDNEXT), sal_uInt16(SID_GUIDE_FINDPREVIOUS),
                              sal_uInt16(SID_GUIDE_CHARACTER), sal_uInt16(SID_GUIDE_PARAGRAPH) })
        rBindings.Invalidate(nSlot);
}

void Shell::StateChanged()
{
    UpdateWindowTitle();
    auto& rBindings = GetViewFrame().GetBindings();
    rBindings.Invalidate(SID_GUIDE_STATUS);
    rBindings.Invalidate(SID_GUIDE_SAVEPROJECT);
    rBindings.Invalidate(SID_GUIDE_EXPORTHTML);
    rBindings.Invalidate(SID_GUIDE_PRINTTOPIC);
    rBindings.Invalidate(SID_GUIDE_PRINTPROJECT);
    rBindings.Invalidate(SID_GUIDE_RENAMETOPIC);
    rBindings.Invalidate(SID_GUIDE_DELETETOPIC);
    rBindings.Invalidate(SID_GUIDE_NEWSUBTOPIC);
    rBindings.Invalidate(SID_GUIDE_TOPICPROPERTIES);
    rBindings.Invalidate(SID_GUIDE_MOVEUP);
    rBindings.Invalidate(SID_GUIDE_MOVEDOWN);
    rBindings.Invalidate(SID_GUIDE_PROMOTE);
    rBindings.Invalidate(SID_GUIDE_DEMOTE);
    rBindings.Invalidate(SID_GUIDE_DUPLICATETOPIC);
    rBindings.Invalidate(SID_GUIDE_PROJECTSETTINGS);
    rBindings.Invalidate(SID_GUIDE_QUICKOPEN);
    InvalidateFormatState();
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

bool Shell::PrepareClose(bool bUI)
{
    if (!SfxViewShell::PrepareClose(bUI))
        return false;
    if (mxPanel)
        if (SfxObjectShell* pDocShell = GetObjectShell())
            pDocShell->SetModified(mxPanel->IsModified());
    const sal_uInt16 nSidebarId = sfx2::sidebar::SidebarChildWindow::GetChildWindowId();
    code::Settings::DockState aState;
    if (SfxChildWindow* pChild = GetViewFrame().GetChildWindow(nSidebarId))
    {
        code::Settings::GetDockState(OUString::number(nSidebarId), aState);
        const SfxChildWinInfo aInfo = pChild->GetInfo();
        aState.bVisible = true;
        aState.aData = u"V2,V,"_ustr + OUString::number(static_cast<sal_Int32>(aInfo.nFlags))
                       + (aInfo.aExtraString.isEmpty() ? OUString() : "," + aInfo.aExtraString);
        code::Settings::SetDockState(OUString::number(nSidebarId), aState);
    }
    else if (code::Settings::GetDockState(OUString::number(nSidebarId), aState))
    {
        aState.bVisible = false;
        code::Settings::SetDockState(OUString::number(nSidebarId), aState);
    }
    return true;
}

bool Shell::AskSaveChanges(const OUString& rAction)
{
    if (!mxPanel || !mxPanel->IsModified())
        return true;
    std::unique_ptr<weld::MessageDialog> xBox(Application::CreateMessageDialog(
        GetViewFrame().GetFrameWeld(), VclMessageType::Question, VclButtonsType::NONE,
        u"Save the changes to \""_ustr + mxPanel->ProjectName() + u"\" before "_ustr + rAction
            + u"?"_ustr));
    xBox->set_secondary_text(u"Your changes will be lost if you don't save them."_ustr);
    xBox->add_button(mxPanel->HasProjectFile() ? u"Save"_ustr : u"Save As…"_ustr, RET_YES);
    xBox->add_button(u"Don't Save"_ustr, RET_NO);
    xBox->add_button(u"Cancel"_ustr, RET_CANCEL);
    xBox->set_default_response(RET_YES);
    switch (xBox->run())
    {
        case RET_YES:
            return DoSaveProject(false);
        case RET_NO:
            return true;
        default:
            return false;
    }
}

bool Shell::DoSaveProject(bool bSaveAs)
{
    if (!mxPanel)
        return false;
    OUString aUrl;
    if (bSaveAs || !mxPanel->HasProjectFile())
    {
        const OUString aDefault = mxPanel->HasProjectFile() ? mxPanel->ProjectName()
                                                             : u"Project.lsguide"_ustr;
        aUrl = PickSaveName(bSaveAs ? u"Save Project As"_ustr : u"Save Project"_ustr, aDefault);
        if (aUrl.isEmpty())
            return false;
    }
    else
        aUrl = mxPanel->ProjectUrl();
    if (!mxPanel->SaveProject(aUrl))
        return false;
    if (aUrl.lastIndexOf('/') > 0)
        msLastFolder = aUrl.copy(0, aUrl.lastIndexOf('/'));
    SetStatusMessage(u"Project saved"_ustr);
    StateChanged();
    return true;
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
        xPicker->appendFilter(
            u"LibreStudio Guide and LibreOffice Help projects"_ustr,
            u"*.lsguide;*.tree"_ustr);
        xPicker->appendFilter(u"LibreStudio Guide projects"_ustr, u"*.lsguide"_ustr);
        xPicker->appendFilter(u"LibreOffice Help documentation trees"_ustr, u"*.tree"_ustr);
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
        if (aUrl.endsWith(u".lsguide.lsguide"_ustr))
            aUrl = aUrl.copy(0, aUrl.getLength() - 8);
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

OUString Shell::PickExportFile(const OUString& rFormatId, const OUString& rProjectName)
{
    OUString aTitle;
    OUString aDefaultName;
    OUString aExtension;
    OUString aFilterName;
    OUString aFilterPattern;
    if (rFormatId == u"html" || rFormatId == u"html-single")
    {
        aTitle = u"Export HTML"_ustr;
        aDefaultName = u"index.html"_ustr;
        aExtension = u".html"_ustr;
        aFilterName = u"HTML files"_ustr;
        aFilterPattern = u"*.html"_ustr;
    }
    else if (rFormatId == u"pdf")
    {
        aTitle = u"Export PDF"_ustr;
        aDefaultName = u"guide.pdf"_ustr;
        aExtension = u".pdf"_ustr;
        aFilterName = u"PDF files"_ustr;
        aFilterPattern = u"*.pdf"_ustr;
    }
    else if (rFormatId == u"odt")
    {
        aTitle = u"Export ODT"_ustr;
        aDefaultName = u"guide.odt"_ustr;
        aExtension = u".odt"_ustr;
        aFilterName = u"ODF text documents"_ustr;
        aFilterPattern = u"*.odt"_ustr;
    }
    else if (rFormatId == u"docx")
    {
        aTitle = u"Export DOCX"_ustr;
        aDefaultName = u"guide.docx"_ustr;
        aExtension = u".docx"_ustr;
        aFilterName = u"Word documents"_ustr;
        aFilterPattern = u"*.docx"_ustr;
    }
    else if (rFormatId == u"epub")
    {
        aTitle = u"Export EPUB"_ustr;
        aDefaultName = u"guide.epub"_ustr;
        aExtension = u".epub"_ustr;
        aFilterName = u"EPUB books"_ustr;
        aFilterPattern = u"*.epub"_ustr;
    }
    else if (rFormatId == u"markdown")
    {
        aTitle = u"Export Markdown"_ustr;
        aDefaultName = u"guide.md"_ustr;
        aExtension = u".md"_ustr;
        aFilterName = u"Markdown files"_ustr;
        aFilterPattern = u"*.md"_ustr;
    }
    else if (rFormatId == u"qch")
    {
        aTitle = u"Export Qt Help"_ustr;
        aDefaultName = u"guide.qch"_ustr;
        aExtension = u".qch"_ustr;
        aFilterName = u"Qt Help files"_ustr;
        aFilterPattern = u"*.qch"_ustr;
    }
    if (!rProjectName.isEmpty() && aDefaultName == u"guide"_ustr + aExtension)
    {
        OUStringBuffer aName;
        for (sal_Int32 i = 0; i < rProjectName.getLength(); ++i)
        {
            const sal_Unicode c = rProjectName[i];
            if ((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9')
                || c == u'-' || c == u'_')
                aName.append(c);
            else if (c == u' ')
                aName.append(u'-');
        }
        if (!aName.isEmpty())
            aDefaultName = aName.makeStringAndClear() + aExtension;
    }
    try
    {
        auto xPicker = ui::dialogs::FilePicker::createWithMode(
            comphelper::getProcessComponentContext(),
            ui::dialogs::TemplateDescription::FILESAVE_SIMPLE);
        xPicker->setTitle(aTitle);
        if (!msLastFolder.isEmpty())
            xPicker->setDisplayDirectory(msLastFolder);
        xPicker->setDefaultName(aDefaultName);
        if (!aFilterName.isEmpty())
            xPicker->appendFilter(aFilterName, aFilterPattern);
        xPicker->appendFilter(u"All files"_ustr, u"*"_ustr);
        if (xPicker->execute() != ui::dialogs::ExecutableDialogResults::OK)
            return OUString();
        const uno::Sequence<OUString> aFiles = xPicker->getSelectedFiles();
        if (!aFiles.hasElements())
            return OUString();
        OUString aUrl = aFiles[0];
        if (!aExtension.isEmpty())
        {
            const OUString aLower = aUrl.toAsciiLowerCase();
            const OUString aDoubleExt = aExtension + aExtension;
            if (aLower.endsWith(aDoubleExt))
                aUrl = aUrl.copy(0, aUrl.getLength() - aExtension.getLength());
            else if (!aLower.endsWith(aExtension))
                aUrl += aExtension;
        }
        const sal_Int32 nSlash = aUrl.lastIndexOf('/');
        if (nSlash > 0)
            msLastFolder = aUrl.copy(0, nSlash);
        return aUrl;
    }
    catch (const uno::Exception& rException)
    {
        SetStatusMessage(u"Cannot ask for a file name: "_ustr + rException.Message);
    }
    return OUString();
}

OUString Shell::PickFolder(const OUString& rTitle, const OUString& rStartFolder)
{
    try
    {
        auto xPicker = ui::dialogs::FolderPicker::create(comphelper::getProcessComponentContext());
        xPicker->setTitle(rTitle);
        xPicker->setDescription(rTitle);
        if (!rStartFolder.isEmpty())
        {
            try
            {
                xPicker->setDisplayDirectory(rStartFolder);
            }
            catch (const uno::Exception&)
            {
            }
        }
        if (xPicker->execute() == ui::dialogs::ExecutableDialogResults::OK)
        {
            OUString aDir = xPicker->getDirectory();
            if (!aDir.isEmpty() && !aDir.endsWith(u"/"_ustr))
                aDir += u"/"_ustr;
            return aDir;
        }
    }
    catch (const uno::Exception& rException)
    {
        SetStatusMessage(u"Cannot ask for a folder: "_ustr + rException.Message);
    }
    return OUString();
}

void Shell::Execute(SfxRequest& rReq)
{
    switch (rReq.GetSlot())
    {
        case SID_GUIDE_NEWPROJECT:
            if (AskSaveChanges(u"creating a new project"_ustr))
                NewProject();
            break;
        case SID_GUIDE_OPENPROJECT:
        {
            if (!AskSaveChanges(u"opening another project"_ustr))
                break;
            const std::vector<OUString> aFiles = PickOpenFiles();
            if (!aFiles.empty())
                OpenProject(aFiles.front());
            break;
        }
        case SID_GUIDE_SAVEPROJECT:
        case SID_SAVEDOC:
        {
            const bool bSaved = DoSaveProject(false);
            if (rReq.GetSlot() == SID_SAVEDOC)
                rReq.SetReturnValue(SfxBoolItem(SID_SAVEDOC, bSaved));
            break;
        }
        case SID_GUIDE_OPENFOLDER:
        {
            if (!AskSaveChanges(u"opening another project"_ustr))
                break;
            const OUString aDir = PickFolder(u"Open Project Folder"_ustr, msLastFolder);
            if (!aDir.isEmpty())
                OpenProject(aDir);
            break;
        }
        case SID_GUIDE_SAVEFOLDER:
        {
            const OUString aDir = PickFolder(u"Save Project As Folder"_ustr, msLastFolder);
            if (!aDir.isEmpty() && mxPanel)
            {
                if (mxPanel->SaveProject(aDir))
                {
                    msLastFolder = aDir.copy(0, aDir.lastIndexOf(u'/', aDir.getLength() - 2));
                    SetStatusMessage(u"Project saved"_ustr);
                    StateChanged();
                }
            }
            break;
        }
        case SID_GUIDE_SAVEPROJECTAS:
        case SID_SAVEASDOC:
        {
            const bool bSaved = DoSaveProject(true);
            if (rReq.GetSlot() == SID_SAVEASDOC)
                rReq.SetReturnValue(SfxBoolItem(SID_SAVEASDOC, bSaved));
            break;
        }
        case SID_GUIDE_EXPORTHTML:
        {
            ExportOptions aOptions;
            if (!RunExportDialog(GetViewFrame().GetFrameWeld(), *mxPanel, aOptions))
                break;
            if (aOptions.aIncluded.empty())
            {
                SetStatusMessage(u"No topics are selected for export"_ustr);
                break;
            }
            const OUString aUrl = PickExportFile(aOptions.aFormatId, mxPanel->ProjectName());
            if (!aUrl.isEmpty())
            {
                OUString aError;
                if (mxPanel->ExportProject(aUrl, aOptions, aError))
                    SetStatusMessage(u"Exported"_ustr);
                else
                    SetStatusMessage(aError);
            }
            break;
        }
        case SID_GUIDE_PRINTTOPIC:
        case SID_GUIDE_PRINTPROJECT:
        {
            OUString aError;
            if (mxPanel->PrintProject(rReq.GetSlot() == SID_GUIDE_PRINTTOPIC, aError))
                SetStatusMessage(u"Printing"_ustr);
            else
                SetStatusMessage(aError);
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
        case SID_GUIDE_MOVEUP:
            if (mxPanel->MoveTopicUp())
                SetStatusMessage(u"Topic moved up"_ustr);
            break;
        case SID_GUIDE_MOVEDOWN:
            if (mxPanel->MoveTopicDown())
                SetStatusMessage(u"Topic moved down"_ustr);
            break;
        case SID_GUIDE_PROMOTE:
            if (mxPanel->PromoteTopic())
                SetStatusMessage(u"Topic promoted"_ustr);
            break;
        case SID_GUIDE_DEMOTE:
            if (mxPanel->DemoteTopic())
                SetStatusMessage(u"Topic demoted"_ustr);
            break;
        case SID_GUIDE_DUPLICATETOPIC:
            if (mxPanel->DuplicateTopic())
                SetStatusMessage(u"Topic duplicated"_ustr);
            break;
        case SID_GUIDE_TOPICPROPERTIES:
            RunTopicPropertiesDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
            break;
        case SID_GUIDE_PROJECTSETTINGS:
            RunProjectSettingsDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
            break;
        case SID_GUIDE_IMPORT:
            RunImportDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
            break;
        case SID_GUIDE_NEWFROMTEMPLATE:
            RunNewTopicTemplateDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
            break;
        case SID_GUIDE_QUICKOPEN:
            RunQuickOpenDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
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
        case SID_GUIDE_STRIKETHROUGH:
            mxPanel->ToggleStrikeout();
            break;
        case SID_GUIDE_SUPERSCRIPT:
            mxPanel->ToggleSuperscript();
            break;
        case SID_GUIDE_SUBSCRIPT:
            mxPanel->ToggleSubscript();
            break;
        case SID_GUIDE_NORMAL:
            mxPanel->ApplyParagraphStyle(ParagraphStyle::Normal);
            break;
        case SID_GUIDE_HEADING1:
            mxPanel->ApplyParagraphStyle(ParagraphStyle::Heading1);
            break;
        case SID_GUIDE_HEADING2:
            mxPanel->ApplyParagraphStyle(ParagraphStyle::Heading2);
            break;
        case SID_GUIDE_HEADING3:
            mxPanel->ApplyParagraphStyle(ParagraphStyle::Heading3);
            break;
        case SID_GUIDE_QUOTE:
            mxPanel->ApplyParagraphStyle(ParagraphStyle::Quote);
            break;
        case SID_GUIDE_CODE:
            mxPanel->ApplyParagraphStyle(ParagraphStyle::Code);
            break;
        case SID_GUIDE_ALIGNLEFT:
            mxPanel->ApplyAlignment(0);
            break;
        case SID_GUIDE_ALIGNCENTER:
            mxPanel->ApplyAlignment(1);
            break;
        case SID_GUIDE_ALIGNRIGHT:
            mxPanel->ApplyAlignment(2);
            break;
        case SID_GUIDE_ALIGNJUSTIFY:
            mxPanel->ApplyAlignment(3);
            break;
        case SID_GUIDE_INCREASEINDENT:
            mxPanel->ChangeIndent(1);
            break;
        case SID_GUIDE_DECREASEINDENT:
            mxPanel->ChangeIndent(-1);
            break;
        case SID_GUIDE_BULLETLIST:
            mxPanel->ToggleBulletList();
            break;
        case SID_GUIDE_NUMBEREDLIST:
            mxPanel->ToggleNumberedList();
            break;
        case SID_GUIDE_HORIZONTALRULE:
            mxPanel->InsertHorizontalRule();
            break;
        case SID_GUIDE_FIND:
            RunFindDialog(GetViewFrame().GetFrameWeld(), *mxPanel, false);
            break;
        case SID_GUIDE_FINDNEXT:
        case SID_GUIDE_FINDPREVIOUS:
        {
            const bool bBackward = rReq.GetSlot() == SID_GUIDE_FINDPREVIOUS;
            if (mxPanel->FindState().aFindWhat.isEmpty())
                SetStatusMessage(u"Type what to find"_ustr);
            else if (mxPanel->FindNext(bBackward))
                SetStatusMessage(OUString());
            else
                SetStatusMessage(u"No matches found"_ustr);
            break;
        }
        case SID_GUIDE_CHARACTER:
            RunCharacterDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
            break;
        case SID_GUIDE_PARAGRAPH:
            RunParagraphDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
            break;
        case SID_GUIDE_INSERTLINK:
            RunLinkDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
            break;
        case SID_GUIDE_INSERTIMAGE:
            RunImageDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
            break;
        case SID_GUIDE_INSERTANCHOR:
            RunAnchorDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
            break;
        case SID_GUIDE_SNIPPETS:
            RunSnippetsDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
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

void Shell::ShowEditorContextMenu(weld::Widget& rParent, const tools::Rectangle& rArea)
{
    if (!mxPanel)
        return;
    GuideEditView& rEditor = mxPanel->Editor();
    std::unique_ptr<weld::Builder> xBuilder(
        Application::CreateBuilder(&rParent, u"guide/ui/menus.ui"_ustr));
    std::unique_ptr<weld::Menu> xMenu = xBuilder->weld_menu(u"editmenu"_ustr);
    if (!xMenu)
        return;

    xMenu->set_active(u"edit_bold"_ustr, rEditor.IsBold());
    xMenu->set_active(u"edit_italic"_ustr, rEditor.IsItalic());
    xMenu->set_active(u"edit_underline"_ustr, rEditor.IsUnderline());
    xMenu->set_active(u"edit_strikethrough"_ustr, rEditor.IsStrikeout());
    xMenu->set_active(u"edit_superscript"_ustr, rEditor.IsSuperscript());
    xMenu->set_active(u"edit_subscript"_ustr, rEditor.IsSubscript());

    const ParagraphStyle eStyle = rEditor.CurrentParagraphStyle();
    xMenu->set_active(u"edit_normal"_ustr, eStyle == ParagraphStyle::Normal);
    xMenu->set_active(u"edit_heading1"_ustr, eStyle == ParagraphStyle::Heading1);
    xMenu->set_active(u"edit_heading2"_ustr, eStyle == ParagraphStyle::Heading2);
    xMenu->set_active(u"edit_heading3"_ustr, eStyle == ParagraphStyle::Heading3);
    xMenu->set_active(u"edit_quote"_ustr, eStyle == ParagraphStyle::Quote);
    xMenu->set_active(u"edit_code"_ustr, eStyle == ParagraphStyle::Code);

    const int nAlign = rEditor.CurrentAlignment();
    xMenu->set_active(u"edit_alignleft"_ustr, nAlign == 0);
    xMenu->set_active(u"edit_aligncenter"_ustr, nAlign == 1);
    xMenu->set_active(u"edit_alignright"_ustr, nAlign == 2);
    xMenu->set_active(u"edit_alignjustify"_ustr, nAlign == 3);

    const ListKind eList = rEditor.CurrentListKind();
    xMenu->set_active(u"edit_bulletlist"_ustr, eList == ListKind::Bullet);
    xMenu->set_active(u"edit_numberedlist"_ustr, eList == ListKind::Numbered);

    const bool bHasSelection = !mxPanel->SelectedText().isEmpty();
    xMenu->set_sensitive(u"edit_cut"_ustr, bHasSelection);
    xMenu->set_sensitive(u"edit_copy"_ustr, bHasSelection);

    const OUString aCommand = xMenu->popup_at_rect(&rParent, rArea);
    if (aCommand == "edit_undo")
        mxPanel->UndoEdit();
    else if (aCommand == "edit_redo")
        mxPanel->RedoEdit();
    else if (aCommand == "edit_cut")
        mxPanel->CutSelection();
    else if (aCommand == "edit_copy")
        mxPanel->CopySelection();
    else if (aCommand == "edit_paste")
        mxPanel->PasteSelection();
    else if (aCommand == "edit_selectall")
        mxPanel->SelectAllText();
    else if (aCommand == "edit_bold")
        mxPanel->ToggleBold();
    else if (aCommand == "edit_italic")
        mxPanel->ToggleItalic();
    else if (aCommand == "edit_underline")
        mxPanel->ToggleUnderline();
    else if (aCommand == "edit_strikethrough")
        mxPanel->ToggleStrikeout();
    else if (aCommand == "edit_superscript")
        mxPanel->ToggleSuperscript();
    else if (aCommand == "edit_subscript")
        mxPanel->ToggleSubscript();
    else if (aCommand == "edit_normal")
        mxPanel->ApplyParagraphStyle(ParagraphStyle::Normal);
    else if (aCommand == "edit_heading1")
        mxPanel->ApplyParagraphStyle(ParagraphStyle::Heading1);
    else if (aCommand == "edit_heading2")
        mxPanel->ApplyParagraphStyle(ParagraphStyle::Heading2);
    else if (aCommand == "edit_heading3")
        mxPanel->ApplyParagraphStyle(ParagraphStyle::Heading3);
    else if (aCommand == "edit_quote")
        mxPanel->ApplyParagraphStyle(ParagraphStyle::Quote);
    else if (aCommand == "edit_code")
        mxPanel->ApplyParagraphStyle(ParagraphStyle::Code);
    else if (aCommand == "edit_alignleft")
        mxPanel->ApplyAlignment(0);
    else if (aCommand == "edit_aligncenter")
        mxPanel->ApplyAlignment(1);
    else if (aCommand == "edit_alignright")
        mxPanel->ApplyAlignment(2);
    else if (aCommand == "edit_alignjustify")
        mxPanel->ApplyAlignment(3);
    else if (aCommand == "edit_increaseindent")
        mxPanel->ChangeIndent(1);
    else if (aCommand == "edit_decreaseindent")
        mxPanel->ChangeIndent(-1);
    else if (aCommand == "edit_bulletlist")
        mxPanel->ToggleBulletList();
    else if (aCommand == "edit_numberedlist")
        mxPanel->ToggleNumberedList();
    else if (aCommand == "edit_insertlink")
        RunLinkDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
    else if (aCommand == "edit_insertanchor")
        RunAnchorDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
    else if (aCommand == "edit_insertimage")
        RunImageDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
    else if (aCommand == "edit_snippets")
        RunSnippetsDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
    else if (aCommand == "edit_horizontalrule")
        mxPanel->InsertHorizontalRule();
    else if (aCommand == "edit_character")
        RunCharacterDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
    else if (aCommand == "edit_paragraph")
        RunParagraphDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
}

void Shell::ShowTopicContextMenu(weld::Widget& rParent, const tools::Rectangle& rArea,
                                 const OUString& rTopicId)
{
    if (!mxPanel)
        return;
    if (!rTopicId.isEmpty() && mxPanel->CurrentTopicId() != rTopicId)
        mxPanel->SelectTopic(rTopicId);
    std::unique_ptr<weld::Builder> xBuilder(
        Application::CreateBuilder(&rParent, u"guide/ui/menus.ui"_ustr));
    std::unique_ptr<weld::Menu> xMenu = xBuilder->weld_menu(u"topicmenu"_ustr);
    if (!xMenu)
        return;
    const OUString aCommand = xMenu->popup_at_rect(&rParent, rArea);
    if (aCommand == "topic_new")
    {
        mxPanel->AddTopic(false);
        SetStatusMessage(u"Topic added"_ustr);
    }
    else if (aCommand == "topic_newsub")
    {
        mxPanel->AddTopic(true);
        SetStatusMessage(u"Subtopic added"_ustr);
    }
    else if (aCommand == "topic_newtemplate")
        RunNewTopicTemplateDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
    else if (aCommand == "topic_rename")
        mxPanel->RequestRenameTopic();
    else if (aCommand == "topic_properties")
        RunTopicPropertiesDialog(GetViewFrame().GetFrameWeld(), *mxPanel);
    else if (aCommand == "topic_moveup")
    {
        if (mxPanel->MoveTopicUp())
            SetStatusMessage(u"Topic moved up"_ustr);
    }
    else if (aCommand == "topic_movedown")
    {
        if (mxPanel->MoveTopicDown())
            SetStatusMessage(u"Topic moved down"_ustr);
    }
    else if (aCommand == "topic_promote")
    {
        if (mxPanel->PromoteTopic())
            SetStatusMessage(u"Topic promoted"_ustr);
    }
    else if (aCommand == "topic_demote")
    {
        if (mxPanel->DemoteTopic())
            SetStatusMessage(u"Topic demoted"_ustr);
    }
    else if (aCommand == "topic_duplicate")
    {
        if (mxPanel->DuplicateTopic())
            SetStatusMessage(u"Topic duplicated"_ustr);
    }
    else if (aCommand == "topic_delete")
    {
        mxPanel->DeleteTopic();
        SetStatusMessage(u"Topic deleted"_ustr);
    }
}

void Shell::GetState(SfxItemSet& rSet)
{
    const bool bHasTopic = mxPanel && mxPanel->HasCurrentTopic();
    GuideEditView* pEditor = bHasTopic ? &mxPanel->Editor() : nullptr;
    const ParagraphStyle eStyle
        = pEditor ? pEditor->CurrentParagraphStyle() : ParagraphStyle::Normal;
    const int nAlign = pEditor ? pEditor->CurrentAlignment() : 0;
    const ListKind eList = pEditor ? pEditor->CurrentListKind() : ListKind::None;

    auto putBool = [&](sal_uInt16 nWhich, bool bValue)
    {
        if (!pEditor)
            rSet.DisableItem(nWhich);
        else
            rSet.Put(SfxBoolItem(nWhich, bValue));
    };

    SfxWhichIter aIter(rSet);
    for (sal_uInt16 nWhich = aIter.FirstWhich(); nWhich; nWhich = aIter.NextWhich())
    {
        switch (nWhich)
        {
            case SID_GUIDE_STATUS:
                rSet.Put(SfxStringItem(nWhich, msMessage.isEmpty() ? u"Ready"_ustr : msMessage));
                break;
            case SID_GUIDE_SAVEPROJECT:
            case SID_GUIDE_DELETETOPIC:
            case SID_GUIDE_RENAMETOPIC:
            case SID_GUIDE_NEWSUBTOPIC:
            case SID_GUIDE_MOVEUP:
            case SID_GUIDE_MOVEDOWN:
            case SID_GUIDE_PROMOTE:
            case SID_GUIDE_DEMOTE:
            case SID_GUIDE_DUPLICATETOPIC:
            case SID_GUIDE_TOPICPROPERTIES:
                if (!mxPanel || !mxPanel->HasCurrentTopic())
                    rSet.DisableItem(nWhich);
                break;
            case SID_GUIDE_QUICKOPEN:
            case SID_GUIDE_EXPORTHTML:
            case SID_GUIDE_PRINTPROJECT:
                if (!mxPanel || !mxPanel->HasTopics())
                    rSet.DisableItem(nWhich);
                break;
            case SID_GUIDE_PRINTTOPIC:
                if (!mxPanel || !mxPanel->HasCurrentTopic())
                    rSet.DisableItem(nWhich);
                break;
            case SID_GUIDE_BOLD:
                putBool(nWhich, pEditor && pEditor->IsBold());
                break;
            case SID_GUIDE_ITALIC:
                putBool(nWhich, pEditor && pEditor->IsItalic());
                break;
            case SID_GUIDE_UNDERLINE:
                putBool(nWhich, pEditor && pEditor->IsUnderline());
                break;
            case SID_GUIDE_STRIKETHROUGH:
                putBool(nWhich, pEditor && pEditor->IsStrikeout());
                break;
            case SID_GUIDE_SUPERSCRIPT:
                putBool(nWhich, pEditor && pEditor->IsSuperscript());
                break;
            case SID_GUIDE_SUBSCRIPT:
                putBool(nWhich, pEditor && pEditor->IsSubscript());
                break;
            case SID_GUIDE_NORMAL:
                putBool(nWhich, eStyle == ParagraphStyle::Normal);
                break;
            case SID_GUIDE_HEADING1:
                putBool(nWhich, eStyle == ParagraphStyle::Heading1);
                break;
            case SID_GUIDE_HEADING2:
                putBool(nWhich, eStyle == ParagraphStyle::Heading2);
                break;
            case SID_GUIDE_HEADING3:
                putBool(nWhich, eStyle == ParagraphStyle::Heading3);
                break;
            case SID_GUIDE_QUOTE:
                putBool(nWhich, eStyle == ParagraphStyle::Quote);
                break;
            case SID_GUIDE_CODE:
                putBool(nWhich, eStyle == ParagraphStyle::Code);
                break;
            case SID_GUIDE_ALIGNLEFT:
                putBool(nWhich, nAlign == 0);
                break;
            case SID_GUIDE_ALIGNCENTER:
                putBool(nWhich, nAlign == 1);
                break;
            case SID_GUIDE_ALIGNRIGHT:
                putBool(nWhich, nAlign == 2);
                break;
            case SID_GUIDE_ALIGNJUSTIFY:
                putBool(nWhich, nAlign == 3);
                break;
            case SID_GUIDE_BULLETLIST:
                putBool(nWhich, eList == ListKind::Bullet);
                break;
            case SID_GUIDE_NUMBEREDLIST:
                putBool(nWhich, eList == ListKind::Numbered);
                break;
            case SID_GUIDE_INCREASEINDENT:
            case SID_GUIDE_DECREASEINDENT:
            case SID_GUIDE_HORIZONTALRULE:
            case SID_GUIDE_FIND:
            case SID_GUIDE_FINDNEXT:
            case SID_GUIDE_FINDPREVIOUS:
            case SID_GUIDE_CHARACTER:
            case SID_GUIDE_PARAGRAPH:
            case SID_GUIDE_INSERTLINK:
            case SID_GUIDE_INSERTANCHOR:
            case SID_GUIDE_INSERTIMAGE:
            case SID_GUIDE_SNIPPETS:
            case SID_GUIDE_INSERTMENU:
                if (!pEditor)
                    rSet.DisableItem(nWhich);
                break;
            default:
                break;
        }
    }
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
