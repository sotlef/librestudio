/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "scribeviewshell.hxx"

#include "appstate.hxx"
#include "editpanel.hxx"
#include "finddialog.hxx" // Edit > Find... / Replace...
#include "macrodialogs.hxx" // the Save Recording and Manage Macros dialogs
#include "macromanager.hxx" // the commands a macro is made of
// Options...: the dialog "Code" wrote and both applications open, and Scribe's
// pages in it (source/optionspages.cxx, which is where the choices live now
// rather than in menu items)
#include "optionsdialog.hxx"
#include "optionspages.hxx"
#include "runmanager.hxx"
#include "runoutputwindow.hxx" // the Output pane the commands' printout goes to
#include "scribedocshell.hxx" // the model this view registers itself with
#include "session.hxx"
#include "settings.hxx" // code/source: the options and histories Find keeps
#include "store.hxx"
#include "windowsdialog.hxx" // Window > Windows..., the tabs all at once

// The encoding table, for the chooser below: the same table a document is read
// with, so that the dialog cannot offer an encoding nothing can write.
#include "encoding.hxx"

// The language table, for the bar's language field: the rows and the order of the
// Syntax menu, so that the two cannot offer different lists of the same thing.
#include "languages.hxx"

#include <com/sun/star/ui/dialogs/ExecutableDialogResults.hpp>
#include <com/sun/star/ui/dialogs/FilePicker.hpp>
#include <com/sun/star/ui/dialogs/TemplateDescription.hpp>
#include <com/sun/star/ui/dialogs/XFilePicker3.hpp>
#include <comphelper/processfactory.hxx>
#include <osl/file.hxx>
#include <sal/log.hxx>
#include <sfx2/bindings.hxx>
#include <sfx2/dispatch.hxx>
#include <sfx2/frame.hxx>
#include <sfx2/msg.hxx>
#include <sfx2/notebookbar/SfxNotebookBar.hxx>
#include <sfx2/objface.hxx>
#include <sfx2/request.hxx>
#include <sfx2/sfxsids.hrc>
#include <sfx2/viewfrm.hxx>
#include <svl/eitem.hxx>
#include <svl/stritem.hxx>
#include <vcl/EnumContext.hxx>
#include <vcl/menu.hxx>
#include <vcl/svapp.hxx>
#include <vcl/syswin.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/ComboBox.hxx>
#include <vcl/weld/Dialog.hxx>
#include <vcl/weld/Label.hxx>
#include <vcl/weld/Widget.hxx>
#include <vcl/weld/Window.hxx>
#include <vcl/window.hxx>

#include <vector>

#include <scribeids.hxx>

// See scribedocshell.cxx for why this is needed.
extern SFX2_DLLPUBLIC constinit const SfxType0 aSfxVoidItem_Impl;

#ifdef _WIN32
// PE needs a definition of this one in the importing image; SFX_TYPEMAP makes
// the generated slot header provide it, the way basctl's typemap.cxx does.
#define SFX_TYPEMAP
#endif
#define ShellClass_scribe_Shell
#include <scribeslots.hxx>

namespace css = com::sun::star;
using namespace css;

// Which is why anything of Code's below is always spelled "::code::": the generated
// codeapi headers hold a com::sun::star::code too, and this directive puts that name
// in reach of the plain spelling, so "code::" names two namespaces here and neither
// wins.  scribe/source/scribeapp.cxx qualifies for the same reason;
// scribe/source/optionspages.cxx does not need the qualification because it never
// asks this directive for names.

namespace scribe
{
Shell* Shell::spInstance = nullptr;

// What makes FrameLoader able to build the view at all: a factory, registered
// under SCRIBE_INTERFACE_VIEWSH (scribe::Shell::RegisterFactory in
// scribeapp.cxx), that news one up for the frame it is loading.  "Default" is the
// name of the one view a model with a single kind of view has -- the same string
// basctl and "Code" pass -- and the braces are the macro's own InitFactory body,
// which is what registers the view with the object shell's factory.
SFX_IMPL_NAMED_VIEWFACTORY(Shell, "Default")
{
    SFX_VIEW_REGISTRATION(DocShell);
}

SFX_IMPL_INTERFACE(scribe_Shell, SfxViewShell)

void scribe_Shell::InitInterface_Impl()
{
    // The Output pane under the editor (scribe/source/runoutputwindow.cxx).  This is
    // the call that lets a view frame of this shell have one at all; "Code" makes it
    // for its own dock (code/source/codeviewshell.cxx) and starmath for its command
    // window, and scribeapp.cxx turns it on once for the application.
    //
    // The status bar still belongs to the object shell's interface
    // (scribedocshell.cxx), and there is still no sidebar.
    GetStaticInterface()->RegisterChildWindow(
        RunOutputChildWindow::GetChildWindowId());
}

Shell* Shell::Current() { return spInstance; }

Shell::Shell(SfxViewFrame& rFrame, SfxViewShell* /*pOldSh*/)
    : SfxViewShell(rFrame, SfxViewShellFlags::NO_NEWWINDOW)
{
    InitPanels();
    spInstance = this;

    // What the user interface here works on, remembered for the announcement that
    // scribeapp.cxx makes once the window is loaded -- the office hands the ribbon
    // the context stored for its frame when the ribbon starts listening
    // (framework/source/services/ContextChangeEventMultiplexer.cxx), and this
    // window's shell is never walked through the SfxShell::Activate() that would
    // otherwise make it, so without these two calls nobody ever says one.  Every
    // real view shell says it (sc/source/ui/view/tabvwsh4.cxx says it from
    // Activate()); Code's Shell only remembers it, as here.
    SetContextName(vcl::EnumContext::GetContextName(vcl::EnumContext::Context::Default));

    // The panel does the tab work on the main thread and reports back here: the
    // status bar's text, the name a document has to get to be saved, and the
    // fact that something changed.
    mxPanel->SetMessageHandler([this](const OUString& rMessage) { SetStatusMessage(rMessage); });
    mxPanel->SetAskForNameHandler([this] { return PickSaveAsName(); });
    mxPanel->SetChangedHandler([this] { StateChanged(); });

    // Started here rather than by the application: the timer writes into the
    // profile, so it must not run before the window it reads the tabs from
    // exists, nor after it is gone.
    mxSession = std::make_unique<SessionKeeper>(*mxPanel);
    mxSession->Start();
}

Shell::~Shell()
{
    if (spInstance == this)
        spInstance = nullptr;
    // Stop the printout's timer and wait for the command the user started, if any is
    // still running: its pane is going away with this window, and a thread handing
    // lines to an application that is on its way out is the one thing a quit should not
    // end up doing.  RunProcess polls the flag Shutdown raises, so the wait is bounded
    // by that poll (200 ms) and not by how long the program wants to run.
    RunManager::Get().Shutdown();
    // No callbacks into this shell from here on: the panel is the one that
    // calls them, and it is going away next.
    if (mxPanel)
    {
        mxPanel->SetChangedHandler(nullptr);
        mxPanel->SetMessageHandler(nullptr);
        mxPanel->SetAskForNameHandler(nullptr);
    }
    // Last write, while the tabs it reads are still there: quitting, closing the
    // window and the application's own shutdown all end here.
    if (mxSession)
        mxSession->WriteNow();
    mxSession.reset();
    SetWindow(nullptr);
    mxPanel.disposeAndClear();}

void Shell::InitPanels()
{
    vcl::Window& rContentWindow = GetViewFrame().GetWindow();

    // The tab strip is a child of the frame's content window and is what
    // SetWindow() registers, not the content window itself -- code/source/
    // codeviewshell.cxx's InitPanels has the long version of why (in short:
    // SfxViewFrame only runs its resize/border layout when a view shell has a
    // window, and it lays *that* out inside the content area, so a LEFT/TOP
    // dock never ends up under the editor).
    mxPanel = VclPtr<EditorPanel>::Create(&rContentWindow);
    mxPanel->Show();
    SetWindow(mxPanel.get());
    mxPanel->SetPosSizePixel(Point(0, 0), rContentWindow.GetOutputSizePixel());
}

void Shell::SetStatusMessage(const OUString& rMessage)
{
    msMessage = rMessage;
    // The sentence is about the tab that is showing -- a Save As says it after the
    // document has moved to its new file, so this is the tab the user is looking at.
    msMessageUrl = mxPanel ? mxPanel->CurrentUrl() : OUString();
    GetViewFrame().GetBindings().Invalidate(SID_SCRIBE_STATUS_LANGUAGE);
}

void Shell::StateChanged()
{
    // For the Syntax and Encoding sub-menus, which are filled by components that
    // cannot reach this window: they ask the document of the tab that is showing,
    // and this is where "showing" is decided.
    const OUString aShown = mxPanel ? mxPanel->CurrentUrl() : OUString();
    SetCurrentTabUrl(aShown);
    UpdateWindowTitle();

    // A tab the message was not said about is showing: this window has nothing to
    // say about it, and the sentence is dropped here rather than only hidden, so
    // that it does not come back on the way back to the tab it was about.
    if (aShown != msMessageUrl)
        msMessage.clear();

    auto& rBindings = GetViewFrame().GetBindings();
    rBindings.Invalidate(SID_SCRIBE_STATUS_LANGUAGE);
    rBindings.Invalidate(SID_SCRIBE_STATUS_SIZE);
    rBindings.Invalidate(SID_SCRIBE_STATUS_POSITION);
    rBindings.Invalidate(SID_SCRIBE_STATUS_LINEENDING);
    rBindings.Invalidate(SID_SCRIBE_STATUS_ENCODING);
    rBindings.Invalidate(SID_SAVEDOC);
    rBindings.Invalidate(SID_SCRIBE_SAVEAS);
    rBindings.Invalidate(SID_SCRIBE_SAVEALL);
    rBindings.Invalidate(SID_SCRIBE_RELOAD);
    rBindings.Invalidate(SID_SCRIBE_CLOSETAB);
    rBindings.Invalidate(SID_SCRIBE_CLOSEALLTABS);
    // Both of these depend on which tabs are there and on whether they hold
    // something unwritten, which is what just changed.
    rBindings.Invalidate(SID_SCRIBE_CLOSEALLBUT);
    rBindings.Invalidate(SID_SCRIBE_CLOSEALLSAVED);
    rBindings.Invalidate(SID_SCRIBE_RENAMEFILE);
    rBindings.Invalidate(SID_SCRIBE_DELETEFILE);
    rBindings.Invalidate(SID_SCRIBE_NEXTTAB);
    rBindings.Invalidate(SID_SCRIBE_PREVIOUS_TAB);
    rBindings.Invalidate(SID_SCRIBE_WINDOWS);
    rBindings.Invalidate(SID_SCRIBE_OPENLASTCLOSED);
    rBindings.Invalidate(SID_SCRIBE_FIND);
    rBindings.Invalidate(SID_SCRIBE_FINDNEXT);
    rBindings.Invalidate(SID_SCRIBE_FINDPREVIOUS);
    rBindings.Invalidate(SID_SCRIBE_REPLACE);
    rBindings.Invalidate(SID_SCRIBE_FOLD);
    rBindings.Invalidate(SID_SCRIBE_UNFOLD);
    rBindings.Invalidate(SID_SCRIBE_FOLDALL);
    rBindings.Invalidate(SID_SCRIBE_UNFOLDALL);
    mxSession->Changed();
}

void Shell::UpdateWindowTitle()
{
    SystemWindow* pWindow = GetViewFrame().GetFrame().GetSystemWindow();
    if (!pWindow)
        return;
    const OUString aLabel = mxPanel ? mxPanel->CurrentTitleLabel() : OUString();
    const OUString aTitle = aLabel.isEmpty()
                                ? u"LibreStudio Scribe"_ustr
                                : aLabel + u" - LibreStudio Scribe"_ustr;
    if (pWindow->GetText() != aTitle)
        pWindow->SetText(aTitle);
}

sal_Int32 Shell::ShowFiles(const std::vector<OUString>& rUrls)
{
    sal_Int32 nFailed = 0;
    for (const OUString& rUrl : rUrls)
    {
        if (rUrl.isEmpty())
            continue;
        if (!mxPanel->ShowDocument(rUrl))
            ++nFailed;
        else
        {
            msMessage.clear(); // showing a tab is its own answer
            NoteFolder(rUrl);
            NoteRecentFile(rUrl);
            ForgetClosedFile(rUrl); // reopened by another route, not a closed tab any more
        }
    }
    mxPanel->FocusEditor();
    return nFailed;
}

OUString Shell::PickReopenEncoding()
{
    weld::Widget* pParent = mxPanel ? mxPanel->DialogParent() : nullptr;
    if (!pParent)
        return OUString();

    const OUString aCurrent = mxPanel->CurrentEncoding();
    std::unique_ptr<weld::Builder> xBuilder(
        Application::CreateBuilder(pParent, u"scribe/ui/encodingdialog.ui"_ustr));
    std::unique_ptr<weld::Dialog> xDialog(xBuilder->weld_dialog(u"ReopenEncodingDialog"_ustr));
    std::unique_ptr<weld::ComboBox> xList(xBuilder->weld_combo_box(u"encodings"_ustr));

    // The name is the item's id, so what comes back is one of the names a document
    // answers with -- no table of translations to keep in step with the other two.
    // The encoding the file was read as is named in its own line: it is the one
    // being moved away from, and the one most worth a second look.
    for (const codeservices::TextEncodingInfo& rInfo : codeservices::TextEncodings())
    {
        const OUString aLabel = rInfo.aName == aCurrent
                                    ? rInfo.aLabel + u"  ("_ustr + rInfo.aName + u")"_ustr
                                    : rInfo.aLabel;
        xList->append(rInfo.aName, aLabel);
    }
    if (!aCurrent.isEmpty())
        xList->set_active_id(aCurrent);
    xList->grab_focus();

    if (xDialog->run() != RET_OK)
        return OUString();
    return xList->get_active_id();
}

OUString Shell::RunWorkingDirectory() const
{
    const OUString aUrl = mxPanel ? mxPanel->CurrentUrl() : OUString();
    // A tab with a file of its own runs the command where its own file is, which is
    // what makes "git status" and "make" mean what the user means by them.  An untitled
    // tab has only the scratch file Scribe keeps it in -- a directory of the user's
    // profile is no one's idea of where to run something, so it gets no opinion and the
    // program starts wherever Scribe itself did.
    if (aUrl.isEmpty() || IsUntitledUrl(aUrl) || !aUrl.startsWith(u"file://"))
        return OUString();
    const sal_Int32 nSlash = aUrl.lastIndexOf('/');
    return nSlash > 0 ? aUrl.copy(0, nSlash) : OUString();
}

OUString Shell::PickRunCommand()
{
    weld::Widget* pParent = mxPanel ? mxPanel->DialogParent() : nullptr;
    if (!pParent)
        return OUString();

    std::unique_ptr<weld::Builder> xBuilder(
        Application::CreateBuilder(pParent, u"scribe/ui/rundialog.ui"_ustr));
    std::unique_ptr<weld::Dialog> xDialog(xBuilder->weld_dialog(u"RunCommandDialog"_ustr));
    std::unique_ptr<weld::Label> xWhere(xBuilder->weld_label(u"where"_ustr));
    std::unique_ptr<weld::ComboBox> xCommand(xBuilder->weld_combo_box(u"command"_ustr));

    // Said before it runs rather than written afterwards into a printout: the answer to
    // "why did that find nothing?" is nearly always that it ran somewhere else.
    const OUString aFolder = RunWorkingDirectory();
    OUString aFolderText;
    if (aFolder.isEmpty())
        aFolderText = u"The command runs wherever Scribe itself was started from."_ustr;
    else
    {
        OUString aPath;
        if (osl::FileBase::getSystemPathFromFileURL(aFolder, aPath) != osl::FileBase::E_None)
            aPath = aFolder;
        aFolderText = u"The command runs in: "_ustr + aPath;
    }
    xWhere->set_label(aFolderText);

    // Newest first, which is what RunManager keeps them in, and the last one already in
    // the entry: the command a user wants next is a variant of the one they just ran,
    // and retyping a compiler invocation is the work the history is here to save.
    for (const OUString& rCommand : RunManager::Get().History())
        xCommand->append_text(rCommand);
    const OUString aLast = RunManager::Get().LastCommandLine();
    if (!aLast.isEmpty())
        xCommand->set_entry_text(aLast);
    xCommand->grab_focus();

    // No Enter handler of its own: the dialog's OK button is its default widget, so the
    // entry's Enter already means run.
    if (xDialog->run() != RET_OK)
        return OUString();
    return xCommand->get_active_text().trim();
}

void Shell::StartRun(const OUString& rCommandLine)
{
    // The pane first, every time -- including when it is already open, which costs
    // nothing.  A command whose printout goes where the user cannot see is
    // indistinguishable from a command that did nothing, and "Run" that looks like
    // nothing happened is the one answer this command must not give.
    SfxViewFrame& rFrame = GetViewFrame();
    rFrame.ShowChildWindow(RunOutputChildWindow::GetChildWindowId());
    rFrame.GetBindings().Invalidate(SID_SCRIBE_RUN_OUTPUT);

    if (!RunManager::Get().Start(rCommandLine, RunWorkingDirectory()))
    {
        SetStatusMessage(
            u"Another command is still running -- its printing is in the Output pane."_ustr);
        return;
    }
    // The pane itself says what is running, so the status bar only says that there is
    // something to look at; the printout's own last line is the answer to the question
    // the user actually asked.  Asked through the one writer of it, because the
    // field that held the last sentence is the one that now says the language.
    SetStatusMessage(OUString());
}

void Shell::NoteFolder(const OUString& rUrl)
{
    if (rUrl.isEmpty() || IsUntitledUrl(rUrl) || !rUrl.startsWith(u"file://"))
        return;
    const sal_Int32 nSlash = rUrl.lastIndexOf('/');
    if (nSlash > 0)
        msLastFolder = rUrl.copy(0, nSlash);
}

std::vector<OUString> Shell::PickOpenFiles()
{
    std::vector<OUString> aFiles;
    try
    {
        auto xPicker = ui::dialogs::FilePicker::createWithMode(
            comphelper::getProcessComponentContext(),
            ui::dialogs::TemplateDescription::FILEOPEN_SIMPLE);
        xPicker->setTitle(u"Open"_ustr);
        // A tabbed text editor opens several files in one go, so the dialog has to
        // allow it
        xPicker->setMultiSelectionMode(true);
        if (!msLastFolder.isEmpty())
            xPicker->setDisplayDirectory(msLastFolder);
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

OUString Shell::PickSaveAsName(const OUString& rTitle)
{
    const OUString aCurrent = mxPanel->CurrentUrl();
    const bool bUntitled = aCurrent.isEmpty() || IsUntitledUrl(aCurrent);
    try
    {
        auto xPicker = ui::dialogs::FilePicker::createWithMode(
            comphelper::getProcessComponentContext(),
            ui::dialogs::TemplateDescription::FILESAVE_SIMPLE);
        xPicker->setTitle(rTitle);
        // The name the tab shows is the name to start from, "New 1" and all -- a
        // Save As that opened with an empty name field would make the user type
        // again what the tab already says.
        if (!bUntitled)
        {
            xPicker->setDisplayDirectory(aCurrent.copy(0, aCurrent.lastIndexOf('/')));
            xPicker->setDefaultName(EditorPanel::DisplayName(aCurrent));
        }
        else if (!msLastFolder.isEmpty())
        {
            xPicker->setDisplayDirectory(msLastFolder);
            xPicker->setDefaultName(u"New.txt"_ustr);
        }
        if (xPicker->execute() != ui::dialogs::ExecutableDialogResults::OK)
            return OUString();
        const uno::Sequence<OUString> aFiles = xPicker->getSelectedFiles();
        if (!aFiles.hasElements())
            return OUString();
        // Where the user just wrote is where the next dialog should start,
        // whoever asked: Save As and the question Save asks of an unnamed
        // document both come through here.
        NoteFolder(aFiles[0]);
        return aFiles[0];
    }
    catch (const uno::Exception& rException)
    {
        SetStatusMessage(u"Cannot ask for a name: "_ustr + rException.Message);
    }
    return OUString();
}

namespace
{
/// Opens one of the status-bar field's menus over the click that asked for it.
/// The field stands at the bottom of the window, so the menu goes up from the
/// click rather than down off the screen -- which is how the office's own language
/// field does it, for the same reason (framework/source/uielement/
/// langselectionstatusbarcontroller.cxx).  The click's own position, in the content
/// window's output coordinates: the bar is below that window, so a pointer over the
/// field stands under its bottom edge and the menu lands above the bar.  Answers 0
/// for Escape, or for a second click that took the menu away.
sal_uInt16 ExecuteBarMenu(vcl::Window* pParent, PopupMenu& rMenu)
{
    const Point aAt = pParent->GetPointerState().maPos;
    return rMenu.Execute(pParent, tools::Rectangle(aAt, aAt),
                         PopupMenuFlags::ExecuteUp | PopupMenuFlags::NoMouseUpClose);
}
} // namespace

vcl::Window* Shell::FieldMenuParent() const
{
    vcl::Window* pParent = GetWindow();
    if (!pParent || !mxPanel || mxPanel->TabCount() == 0)
        return nullptr;
    return pParent;
}

void Shell::ShowEncodingMenu()
{
    // The handful worth a row on the bar's field, in the short words -- the ones
    // that field itself prints, so that the row and the field do not call one
    // encoding two names.  Named rather than taken as the first rows of the table,
    // so that a table that loses or renames one of them shows up as an item this
    // menu stops offering rather than as a menu quietly offering something
    // else in its place.  The encoding of the machine is not among them: where the
    // locale is UTF-8 it is a second way of saying UTF-8, and the one word it goes
    // by asks the user to know what their locale is.  It stays where it is an
    // answer rather than a choice -- the Encoding menu and the reopen dialog.
    struct Quick
    {
        const char* pName;
        const char* pShown;
    };
    static constexpr Quick aQuick[] = { { "UTF-8", "UTF-8" },
                                        { "UTF-8-BOM", "UTF-8 with BOM" },
                                        { "UTF-16LE", "UTF-16LE" },
                                        { "UTF-16BE", "UTF-16BE" } };

    vcl::Window* pParent = FieldMenuParent();
    if (!pParent)
        return; // nothing open: no encoding to write in or to read over as

    const OUString aCurrent = mxPanel->CurrentEncoding();
    VclPtr<PopupMenu> xMenu(VclPtr<PopupMenu>::Create());
    // What each item asks of the tab, in the order the items stand: the popup
    // answers with a menu id, and the ids run over both blocks from 1.
    std::vector<OUString> aAsked;
    sal_uInt16 nId = 1;
    const auto addBlock = [&xMenu, &aAsked, &nId, &aCurrent](const OUString& rPrefix) {
        for (const Quick& rQuick : aQuick)
        {
            const OUString aName = OUString::createFromAscii(rQuick.pName);
            if (!codeservices::IsTextEncodingName(aName))
                continue;
            // The asked-for encoding after the prefix, and marked the way the
            // Encoding menu marks the encoding in use.
            xMenu->InsertItem(nId, rPrefix + OUString::createFromAscii(rQuick.pShown),
                              MenuItemBits::RADIOCHECK);
            xMenu->CheckItem(nId, aName == aCurrent);
            aAsked.push_back(aName);
            ++nId;
        }
        xMenu->InsertSeparator();
    };

    // The order of the two blocks, conversion first: what the text will be written
    // in, which is the Encoding menu's own business and changes nothing on the
    // screen; then, below the line, the bytes on disk read again as something
    // else.  The second block keeps the words the bar itself uses for that act
    // ("Read as UTF-8", which the tab says once it is done) rather than "Encode in",
    // which reads too much like the first block.
    addBlock(u"Convert to "_ustr);
    const sal_uInt16 nReadFirst = static_cast<sal_uInt16>(aAsked.size() + 1);
    addBlock(u"Read as "_ustr);

    // Reading the bytes over again needs bytes: the command is greyed in the menu
    // bar for a tab with no file of its own, and a popup that offered the row
    // anyway would answer its click with the frame's silence -- it hides a greyed
    // row rather than showing it greyed, so greying it here is not an option
    // either.  The row is simply not there for such a tab.
    const sal_uInt16 nReopenId = mxPanel->IsUntitled(mxPanel->CurrentUrl()) ? 0 : nId;
    if (nReopenId != 0)
        xMenu->InsertItem(nReopenId, u"Reopen with Encoding..."_ustr);

    const sal_uInt16 nChosen = ExecuteBarMenu(pParent, *xMenu);
    if (nChosen == 0)
        return; // Escape, or a second click that took the menu away

    if (nChosen == nReopenId)
    {
        // Asked the way the menu bar asks it: the dialog wants a window, which is
        // this shell's to give, and the command already carries the rest.
        GetViewFrame().GetDispatcher()->Execute(SID_SCRIBE_REOPEN_ENCODING);
        return;
    }
    if (nChosen > aAsked.size())
        return;

    const OUString& rEncoding = aAsked[nChosen - 1];
    if (nChosen < nReadFirst)
        mxPanel->ConvertCurrentTo(rEncoding);
    else
        mxPanel->ReopenCurrentAs(rEncoding);
}

void Shell::ShowLanguageMenu()
{
    vcl::Window* pParent = FieldMenuParent();
    if (!pParent)
        return; // nothing open: no language named, none to choose

    // The Syntax menu's own rows, in its order and with its mark: the bar's field
    // prints the language the tab is read as, so a click on it has to offer what
    // the menu bar offers, or the two name one tab two ways.  The first row chooses
    // nothing of ours, which gives the file's name its say back -- the row is the
    // menu's, in its words, because the two mark one state.
    const OUString aMarked = mxPanel->CurrentLanguageChoice();
    VclPtr<PopupMenu> xMenu(VclPtr<PopupMenu>::Create());
    // One entry per row, in id order, empty for the row that chooses nothing; a
    // separator takes neither an id nor an entry, which is why the two are kept
    // apart, as in the encoding menu above.
    std::vector<OUString> aMimeTypes;
    xMenu->InsertItem(1, u"Auto Detect (from the file name)"_ustr, MenuItemBits::RADIOCHECK);
    aMimeTypes.push_back(OUString());
    xMenu->InsertSeparator();
    sal_uInt16 nId = 2;
    for (const LanguageInfo& rInfo : KnownLanguages())
    {
        xMenu->InsertItem(nId, rInfo.aName, MenuItemBits::RADIOCHECK);
        aMimeTypes.push_back(rInfo.aMimeType);
        ++nId;
    }
    for (size_t i = 0; i < aMimeTypes.size(); ++i)
        xMenu->CheckItem(static_cast<sal_uInt16>(i + 1), aMimeTypes[i] == aMarked);

    const sal_uInt16 nChosen = ExecuteBarMenu(pParent, *xMenu);
    if (nChosen == 0 || nChosen > aMimeTypes.size())
        return;
    mxPanel->SetCurrentLanguage(aMimeTypes[nChosen - 1]);
}

void Shell::ShowLineEndingMenu()
{
    vcl::Window* pParent = FieldMenuParent();
    if (!pParent)
        return; // nothing open: no line written with any ending

    // The field's own words for the three, so that the row and the field the click
    // came from cannot name one ending two ways; the order is the one "Code"'s
    // editor buttons use for the same three conversions.
    struct Row
    {
        LineEndingKind eKind;
        const char* pShown;
    };
    static constexpr Row aRows[] = { { LineEndingKind::CRLF, "Windows (CR LF)" },
                                     { LineEndingKind::LF, "Unix (LF)" },
                                     { LineEndingKind::CR, "Macintosh (CR)" } };

    // The ending the file has gets the mark.  A file written with more than one has
    // no row to mark: that is the truth, where any row that was marked would be
    // wrong about half the lines.
    const LineEndingKind eNow = mxPanel->CurrentLineEnding();
    VclPtr<PopupMenu> xMenu(VclPtr<PopupMenu>::Create());
    std::vector<LineEndingKind> aAsked;
    sal_uInt16 nId = 1;
    for (const Row& rRow : aRows)
    {
        xMenu->InsertItem(nId, OUString::createFromAscii(rRow.pShown), MenuItemBits::RADIOCHECK);
        xMenu->CheckItem(nId, rRow.eKind == eNow);
        aAsked.push_back(rRow.eKind);
        ++nId;
    }

    const sal_uInt16 nChosen = ExecuteBarMenu(pParent, *xMenu);
    if (nChosen == 0 || nChosen > aAsked.size())
        return;
    mxPanel->ConvertCurrentLineEndings(aAsked[nChosen - 1]);
}

void Shell::ShowFileMenu()
{
    vcl::Window* pParent = FieldMenuParent();
    if (!pParent)
        return; // nothing open, so no file to name or to open a folder for

    // A length is nothing to choose, so the field answers with the three things
    // there is to ask of the file whose length it prints.  The words and the order
    // are the Tools menu's, and the rows dispatch those commands rather than doing
    // the work: the commands carry their own answers, their own grey-out for a tab
    // with no file of its own, and the sentence each of them says when it is done.
    struct Row
    {
        sal_uInt16 nSlot;
        const char* pShown;
    };
    static constexpr Row aRows[] = { { SID_SCRIBE_COPYFILEPATH, "Copy File Path" },
                                     { SID_SCRIBE_COPYFILENAME, "Copy File Name" },
                                     { SID_SCRIBE_OPENFILEDIR, "Open Containing Folder" } };

    // A tab on a document with no file has no path to copy and no folder to open,
    // and greying the rows is no answer here: a popup hides what it greys out and
    // puts a row of its own, "[No selection possible]", in the place of the whole
    // menu (measured 2026-11-28).  So the click passes for this tab the way it
    // passes when no tab stands open at all, saying nothing: the tab's own name and
    // the length in the field are already the whole reason there is nothing to
    // copy, and a sentence about it would only push the fixed fields of the bar
    // apart to repeat them.
    if (mxPanel->IsUntitled(mxPanel->CurrentUrl()))
        return;

    VclPtr<PopupMenu> xMenu(VclPtr<PopupMenu>::Create());
    std::vector<sal_uInt16> aAsked;
    sal_uInt16 nId = 1;
    for (const Row& rRow : aRows)
    {
        xMenu->InsertItem(nId, OUString::createFromAscii(rRow.pShown));
        aAsked.push_back(rRow.nSlot);
        ++nId;
    }

    const sal_uInt16 nChosen = ExecuteBarMenu(pParent, *xMenu);
    if (nChosen == 0 || nChosen > aAsked.size())
        return;
    GetViewFrame().GetDispatcher()->Execute(aAsked[nChosen - 1]);
}

void Shell::Execute(SfxRequest& rReq)
{
    switch (rReq.GetSlot())
    {
        // The bar is built and owned by the office; all Scribe has to say is whether
        // the mode that asked for one is still the active one, and which file the
        // bar is described in (StateMethod below).
        case SID_NOTEBOOKBAR:
        {
            const SfxStringItem* pFile = rReq.GetArg<SfxStringItem>(SID_NOTEBOOKBAR);
            if (sfx2::SfxNotebookBar::IsActive())
                sfx2::SfxNotebookBar::ExecMethod(GetViewFrame().GetBindings(),
                                                 pFile ? pFile->GetValue() : OUString());
            else
                sfx2::SfxNotebookBar::CloseMethod(GetViewFrame().GetBindings());
            break;
        }
        case SID_SCRIBE_NEWFILE:
            mxPanel->NewUntitled();
            break;
        case SID_SCRIBE_OPENFILE:
        {
            // File > Recent Files items carry the file to open as the argument
            // (ScribeArgFileUrl), so the same command serves both: the picker
            // when nothing came along, and one named file when it did.  A file
            // that will not open is dropped from the list -- the menu entry is
            // a promise the list should stop making once it has moved or gone.
            if (const SfxStringItem* pFile = rReq.GetArg<SfxStringItem>(SID_SCRIBE_ARG_FILEURL))
            {
                const OUString aUrl = pFile->GetValue();
                if (!aUrl.isEmpty() && ShowFiles({ aUrl }) != 0)
                    RemoveRecentFile(aUrl);
                break;
            }
            const std::vector<OUString> aFiles = PickOpenFiles();
            if (const sal_Int32 nFailed = ShowFiles(aFiles))
                SetStatusMessage(OUString::number(nFailed)
                                 + (nFailed == 1 ? u" file cannot be opened"_ustr
                                                 : u" files cannot be opened"_ustr));
            break;
        }
        case SID_SCRIBE_OPENLASTCLOSED:
        {
            OUString aUrl;
            if (!TakeLastClosedFile(aUrl))
            {
                SetStatusMessage(u"No closed file to reopen."_ustr);
                break;
            }
            if (ShowFiles({ aUrl }) != 0)
                RemoveRecentFile(aUrl);
            break;
        }
        case SID_SAVEDOC:
            // The office's own .uno:Save, answered here rather than by the
            // model, which has nothing to save.  An untitled tab turns it into
            // Save As (the panel asks its name through PickSaveAsName).
            mxPanel->SaveCurrentDocument();
            break;
        case SID_SCRIBE_SAVEAS:
        {
            const OUString aUrl = PickSaveAsName();
            if (!aUrl.isEmpty() && mxPanel->SaveCurrentDocumentAs(aUrl))
                NoteFolder(aUrl);
            break;
        }
        // Rename asks for the name through the same picker Save As uses -- starting
        // from the tab's own name in the tab's own folder -- and then does the one
        // thing Save As must not do: writes nothing.  The reason the panel says (an
        // untitled tab has no file of the user's, the name is taken) reaches the bar
        // through the panel's message handler, so nothing is said here.
        case SID_SCRIBE_RENAMEFILE:
        {
            const OUString aUrl = PickSaveAsName(u"Rename"_ustr);
            if (!aUrl.isEmpty() && mxPanel->RenameCurrentDocument(aUrl))
                NoteFolder(aUrl);
            break;
        }
        case SID_SCRIBE_DELETEFILE:
            mxPanel->DeleteCurrentDocument();
            break;
        case SID_SCRIBE_SAVEALL:
            if (mxPanel->SaveAllDocuments() < 0)
                SetStatusMessage(u"Not every document could be saved."_ustr);
            break;
        case SID_SCRIBE_RELOAD:
            mxPanel->ReloadCurrentDocument();
            break;
        case SID_SCRIBE_REOPEN_ENCODING:
        {
            // Asked for the encoding, then handed to the tab: the document is the
            // one that reads the file, and it tells the view and the session what
            // it decided, so this only carries the answer.
            const OUString aEncoding = PickReopenEncoding();
            if (!aEncoding.isEmpty())
                mxPanel->ReopenCurrentAs(aEncoding);
            break;
        }
        case SID_SCRIBE_FIND:
        case SID_SCRIBE_REPLACE:
            if (mxPanel && mxPanel->TabCount() != 0)
            {
                RunFindDialog(rReq.GetFrameWeld(), *mxPanel,
                              rReq.GetSlot() == SID_SCRIBE_REPLACE);
                mxPanel->FocusEditor();
            }
            break;
        case SID_SCRIBE_FINDNEXT:
        case SID_SCRIBE_FINDPREVIOUS:
        {
            if (!mxPanel || mxPanel->TabCount() == 0)
                break;
            const bool bNext = rReq.GetSlot() == SID_SCRIBE_FINDNEXT;
            const ::code::BehaviorSettings aSettings = ::code::Settings::GetBehavior();
            const OUString aFind = aSettings.aFindHistory.empty()
                                       ? OUString()
                                       : aSettings.aFindHistory.front();
            if (aFind.isEmpty())
            {
                // Nothing has been searched for yet: ask for it the way Find does.
                RunFindDialog(rReq.GetFrameWeld(), *mxPanel, false);
                mxPanel->FocusEditor();
                break;
            }
            FindOptions aOptions;
            aOptions.bMatchCase = aSettings.bFindMatchCase;
            aOptions.bWholeWord = aSettings.bFindWholeWord;
            switch (aSettings.nFindMode)
            {
                case ::code::BehaviorSettings::FindExtended:
                    aOptions.eMode = FindMode::Extended;
                    break;
                case ::code::BehaviorSettings::FindRegex:
                    aOptions.eMode = FindMode::Regex;
                    break;
                default:
                    aOptions.eMode = FindMode::Normal;
                    break;
            }
            aOptions.bBackward = aSettings.bFindBackward;
            aOptions.bWrapAround = aSettings.bFindWrapAround;
            const bool bBackward = bNext ? aSettings.bFindBackward : !aSettings.bFindBackward;
            const FindOutcome aOutcome = mxPanel->FindNext(aFind, aOptions, bBackward);
            switch (aOutcome.eStatus)
            {
                case FindStatus::Found:
                    SetStatusMessage(OUString());
                    mxPanel->FocusEditor();
                    break;
                case FindStatus::NotFound:
                    SetStatusMessage(u"No matches found."_ustr);
                    break;
                case FindStatus::InvalidPattern:
                    SetStatusMessage(u"The regular expression is not valid."_ustr);
                    break;
                default:
                    break;
            }
            break;
        }
        case SID_SCRIBE_FOLD:
            mxPanel->DoFoldCommand(FoldCommand::Fold);
            break;
        case SID_SCRIBE_UNFOLD:
            mxPanel->DoFoldCommand(FoldCommand::Unfold);
            break;
        case SID_SCRIBE_FOLDALL:
            mxPanel->DoFoldCommand(FoldCommand::FoldAll);
            break;
        case SID_SCRIBE_UNFOLDALL:
            mxPanel->DoFoldCommand(FoldCommand::UnfoldAll);
            break;
        case SID_SCRIBE_STATUS_LANGUAGE:
            // The bar's four clickable fields, in the order they stand.  Each of
            // them keeps answering with what it answered (GetState below), which is
            // what makes the mark in the menu a click opens the same answer the
            // field shows rather than a second one to keep in step.
            ShowLanguageMenu();
            break;
        case SID_SCRIBE_STATUS_SIZE:
            ShowFileMenu();
            break;
        case SID_SCRIBE_STATUS_POSITION:
            // One action stands behind this field, so the click is that action
            // rather than a menu holding one row -- the same reason a menu with
            // nothing in it is refused.  The dialog puts the caret where the user
            // asked for it and takes the focus back itself.
            mxPanel->DoToolCommand(ToolCommand::GoToLine);
            break;
        case SID_SCRIBE_STATUS_LINEENDING:
            ShowLineEndingMenu();
            break;
        case SID_SCRIBE_STATUS_ENCODING:
            // The bar's encoding field, clicked.  The field goes on answering with
            // the encoding the tab has (GetState below), which is what makes the
            // mark in the menu the click opens the same answer rather than a second
            // one to keep in step.
            ShowEncodingMenu();
            break;
        case SID_SCRIBE_CLOSETAB:
            mxPanel->CloseCurrentTab();
            break;
        case SID_SCRIBE_CLOSEALLTABS:
            mxPanel->CloseAllTabs();
            break;
        // Said out loud when it stopped early: a command that closed four of seven
        // tabs and then met "Cancel" looks like a command that did not work, and the
        // one sentence that tells the two apart is what the bar is for.
        case SID_SCRIBE_CLOSEALLBUT:
        {
            const sal_Int32 nLeft = mxPanel->CloseAllButCurrent();
            if (nLeft > 1)
                SetStatusMessage(OUString::number(nLeft - 1)
                                 + u" other tabs are still open - one was not closed");
            break;
        }
        case SID_SCRIBE_CLOSEALLSAVED:
            mxPanel->CloseAllSaved();
            break;
        case SID_SCRIBE_NEXTTAB:
            mxPanel->ShowAdjacentTab(true);
            break;
        case SID_SCRIBE_PREVIOUS_TAB:
            mxPanel->ShowAdjacentTab(false);
            break;
        case SID_SCRIBE_WINDOWS:
            // Whatever the dialog did to the tabs -- showed one, wrote one, closed
            // some -- is done to them through the panel, so the StateChanged below
            // that every other answer ends with is all this has to leave behind.
            // The keyboard goes back to the text, which is where it was asked from.
            RunWindowsDialog(rReq.GetFrameWeld(), *mxPanel);
            mxPanel->FocusEditor();
            break;
        case SID_SCRIBE_GOTOLINE:
            mxPanel->DoToolCommand(ToolCommand::GoToLine);
            break;
        case SID_SCRIBE_DUPLICATELINE:
            mxPanel->DoToolCommand(ToolCommand::DuplicateLine);
            break;
        case SID_SCRIBE_DELETELINE:
            mxPanel->DoToolCommand(ToolCommand::DeleteLine);
            break;
        case SID_SCRIBE_SELECTWORD:
            mxPanel->DoToolCommand(ToolCommand::SelectWord);
            break;
        case SID_SCRIBE_UPPERCASE:
            mxPanel->DoToolCommand(ToolCommand::UpperCase);
            break;
        case SID_SCRIBE_LOWERCASE:
            mxPanel->DoToolCommand(ToolCommand::LowerCase);
            break;
        case SID_SCRIBE_INVERTCASE:
            mxPanel->DoToolCommand(ToolCommand::InvertCase);
            break;
        case SID_SCRIBE_TOGGLECOMMENT:
            mxPanel->DoToolCommand(ToolCommand::ToggleComment);
            break;
        case SID_SCRIBE_MOVELINEUP:
            mxPanel->DoToolCommand(ToolCommand::MoveLineUp);
            break;
        case SID_SCRIBE_MOVELINEDOWN:
            mxPanel->DoToolCommand(ToolCommand::MoveLineDown);
            break;
        case SID_SCRIBE_INDENTBLOCK:
            mxPanel->DoToolCommand(ToolCommand::IndentBlock);
            break;
        case SID_SCRIBE_OUTDENTBLOCK:
            mxPanel->DoToolCommand(ToolCommand::OutdentBlock);
            break;
        case SID_SCRIBE_TABTOSPACE:
            mxPanel->DoToolCommand(ToolCommand::TabsToSpaces);
            break;
        case SID_SCRIBE_SPACETOTAB:
            mxPanel->DoToolCommand(ToolCommand::SpacesToTabs);
            break;
        case SID_SCRIBE_ZOOMIN:
            mxPanel->DoToolCommand(ToolCommand::ZoomIn);
            break;
        case SID_SCRIBE_ZOOMOUT:
            mxPanel->DoToolCommand(ToolCommand::ZoomOut);
            break;
        case SID_SCRIBE_ZOOMRESET:
            mxPanel->DoToolCommand(ToolCommand::ZoomReset);
            break;
        case SID_SCRIBE_OBSERVMODE:
            // The item's check mark follows the view's own flag, which StateChanged
            // below has just invalidated -- so this is the toggle and nothing else.
            mxPanel->DoToolCommand(ToolCommand::ToggleObserveMode);
            break;
        case SID_SCRIBE_COPYFILEPATH:
            mxPanel->CopyFileLocation(true);
            break;
        case SID_SCRIBE_COPYFILENAME:
            mxPanel->CopyFileLocation(false);
            break;
        case SID_SCRIBE_OPENFILEDIR:
            mxPanel->OpenContainingFolder();
            break;
        case SID_SCRIBE_RUN:
        case SID_SCRIBE_RETRUN:
        {
            // Run asks; Run Again uses the command the last one used.  Both end in the
            // same body, because the second is the same work with the answer already
            // known -- and it has to be the same body or the two start meaning
            // different things the first time one of them is changed.
            const OUString aCommand = rReq.GetSlot() == SID_SCRIBE_RUN
                                          ? PickRunCommand()
                                          : RunManager::Get().LastCommandLine();
            if (!aCommand.isEmpty())
                StartRun(aCommand);
            break;
        }
        case SID_SCRIBE_RUN_OUTPUT:
            // The pane's own show/hide, asked of the view frame, which is the one that
            // owns where a child window sits.  Nothing else to do: the printout lives in
            // RunManager rather than in the pane, so hiding it costs nothing.
            GetViewFrame().ToggleChildWindow(RunOutputChildWindow::GetChildWindowId());
            GetViewFrame().GetBindings().Invalidate(SID_SCRIBE_RUN_OUTPUT);
            break;
        case SID_SCRIBE_MACRO_RECORD:
        {
            // One command for both halves, and it says which half it just did --
            // the tick in the menu is too small a signal to trust while the user is
            // busy doing the commands they are recording.
            MacroManager& rMacros = MacroManager::Get();
            if (rMacros.IsRecording())
            {
                const sal_Int32 nSteps = rMacros.StopRecording();
                SetStatusMessage(nSteps == 0
                                     ? u"Recording stopped -- nothing was asked for while it was on."_ustr
                                     : OUString::number(nSteps)
                                           + u" commands recorded: Ctrl+Shift+P replays them, "
                                             "Ctrl+Shift+M keeps them."_ustr);
            }
            else if (rMacros.IsPlaying())
                SetStatusMessage(
                    u"A macro is being replayed -- there is nothing to record on top of it."_ustr);
            else if (!rMacros.StartRecording(GetViewFrame()))
                SetStatusMessage(u"Recording cannot start in this window."_ustr);
            else
                SetStatusMessage(u"Recording commands.  What you type into the text is not a "
                                 "command and is not recorded; Ctrl+Shift+R again stops it."_ustr);
            GetViewFrame().GetBindings().Invalidate(SID_SCRIBE_MACRO_RECORD);
            break;
        }
        case SID_SCRIBE_MACRO_PLAY:
        {
            OUString aError;
            const sal_Int32 nPlayed
                = MacroManager::Get().Play(GetViewFrame(), MacroManager::Get().Last(), aError);
            if (!aError.isEmpty())
                SetStatusMessage(aError);
            else if (nPlayed == 0)
                SetStatusMessage(u"Nothing to replay yet -- record the commands first."_ustr);
            else
                SetStatusMessage(u"Replayed "_ustr + OUString::number(nPlayed) + u" commands."_ustr);
            break;
        }
        case SID_SCRIBE_MACRO_SAVE:
        {
            const OUString aName
                = PickMacroName(mxPanel ? mxPanel->DialogParent() : nullptr,
                                sal_Int32(MacroManager::Get().Last().size()));
            if (aName.isEmpty())
                break;
            MacroManager::Get().SaveMacro(aName, MacroManager::Get().Last());
            SetStatusMessage(u"Macro ""_ustr + aName + u"" is saved -- Macros > Manage Macros runs "
                             "it, in any session."_ustr);
            break;
        }
        case SID_SCRIBE_MACRO_MANAGE:
        {
            const OUString aName = ManageMacros(mxPanel ? mxPanel->DialogParent() : nullptr);
            if (aName.isEmpty())
                break;
            // The dialog has closed and gone by now: a command replayed while a
            // dialog of its own is open is work the user cannot see happen.
            const std::vector<MacroStep>* pSteps = nullptr;
            for (const Macro& rMacro : MacroManager::Get().Macros())
                if (rMacro.aName == aName)
                    pSteps = &rMacro.aSteps;
            if (!pSteps)
                break;
            OUString aError;
            const sal_Int32 nPlayed = MacroManager::Get().Play(GetViewFrame(), *pSteps, aError);
            if (!aError.isEmpty())
                SetStatusMessage(aError);
            else
                SetStatusMessage(aName + u": "_ustr + OUString::number(nPlayed)
                                 + u" commands."_ustr);
            break;
        }
        // --- Options -------------------------------------------------------
        //
        // The one command of the menu: the window the choices live in.  Scribe's pages
        // are scribe/source/optionspages.cxx, and the dialog that shows them is the one
        // "Code" wrote -- including its .ui, which is how the editor's dialogs already
        // work here (code::CodeEditView loads code/ui/gotolinedialog.ui, and Scribe
        // depends on code_uiconfig for that).
        //
        // The dialog writes the settings files itself when it closes with OK, so all
        // that is left here is to tell the tabs that the editor's rules and the tab
        // strip's marks may have changed -- the same thing "Code" does with the answer
        // (code/source/codeviewshell.cxx).
        case SID_SCRIBE_OPTIONS:
            if (::code::RunOptionsDialog(GetViewFrame().GetFrameWeld(), GetOptionsPages(),
                                         u"code/ui/optionsdialog.ui"_ustr)
                && mxPanel)
            {
                mxPanel->SettingsChanged();
                SetStatusMessage(u"Options saved."_ustr);
            }
            break;
        case SID_COPY:
            mxPanel->DoEditCommand(EditCommand::Copy);
            break;
        case SID_CUT:
            mxPanel->DoEditCommand(EditCommand::Cut);
            break;
        case SID_PASTE:
            mxPanel->DoEditCommand(EditCommand::Paste);
            break;
        case SID_UNDO:
            mxPanel->DoEditCommand(EditCommand::Undo);
            break;
        case SID_REDO:
            mxPanel->DoEditCommand(EditCommand::Redo);
            break;
        case SID_SELECTALL:
            mxPanel->DoEditCommand(EditCommand::SelectAll);
            break;
        default:
            SAL_WARN("scribe", "unhandled command: " << rReq.GetSlot());
            break;
    }

    rReq.Done();

    // Wherever the command left the tabs, that is what the status bar and the
    // session have to follow.
    StateChanged();
}

void Shell::GetState(SfxItemSet& rSet)
{
    const sal_Int32 nTabs = mxPanel ? mxPanel->TabCount() : 0;
    const OUString aUrl = mxPanel ? mxPanel->CurrentUrl() : OUString();

    // Everything that works on the tab that is showing needs a tab; Reload also
    // needs that tab to have a file of its own.
    static const sal_uInt16 aNeedTab[]
        = { SID_SAVEDOC, SID_SCRIBE_SAVEAS,      SID_SCRIBE_RELOAD,      SID_SCRIBE_CLOSETAB,
            SID_SCRIBE_CLOSEALLTABS, SID_SCRIBE_NEXTTAB, SID_SCRIBE_PREVIOUS_TAB,
            SID_SCRIBE_WINDOWS,      SID_SCRIBE_REOPEN_ENCODING,      SID_SCRIBE_GOTOLINE,
            SID_SCRIBE_DUPLICATELINE,        SID_SCRIBE_DELETELINE,
            SID_SCRIBE_SELECTWORD,           SID_SCRIBE_UPPERCASE,
            SID_SCRIBE_LOWERCASE,            SID_SCRIBE_INVERTCASE,
            SID_SCRIBE_TOGGLECOMMENT,        SID_SCRIBE_MOVELINEUP,
            SID_SCRIBE_MOVELINEDOWN,         SID_SCRIBE_INDENTBLOCK,
            SID_SCRIBE_OUTDENTBLOCK,         SID_SCRIBE_TABTOSPACE,
            SID_SCRIBE_SPACETOTAB,           SID_SCRIBE_ZOOMIN,
            SID_SCRIBE_ZOOMOUT,              SID_SCRIBE_ZOOMRESET,
            SID_SCRIBE_OBSERVMODE,           SID_SCRIBE_COPYFILEPATH,
            SID_SCRIBE_COPYFILENAME,         SID_SCRIBE_OPENFILEDIR,
            SID_SCRIBE_RENAMEFILE,           SID_SCRIBE_DELETEFILE,
            SID_SCRIBE_FIND,                 SID_SCRIBE_FINDNEXT,
            SID_SCRIBE_FINDPREVIOUS,         SID_SCRIBE_REPLACE,
            SID_SCRIBE_FOLD,                 SID_SCRIBE_UNFOLD,
            SID_SCRIBE_FOLDALL,              SID_SCRIBE_UNFOLDALL };
    for (sal_uInt16 nSlot : aNeedTab)
        if (rSet.GetItemState(nSlot, false) != SfxItemState::UNKNOWN && nTabs == 0)
            rSet.DisableItem(nSlot);
    // Reading the file again -- as it is, or as another encoding -- needs a tab
    // that has a file of its own; a new document has only the bytes Scribe writes.
    static const sal_uInt16 aNeedFile[] = { SID_SCRIBE_RELOAD, SID_SCRIBE_REOPEN_ENCODING,
                                            SID_SCRIBE_COPYFILEPATH, SID_SCRIBE_COPYFILENAME,
                                            SID_SCRIBE_OPENFILEDIR,  SID_SCRIBE_RENAMEFILE,
                                            SID_SCRIBE_DELETEFILE };
    for (sal_uInt16 nSlot : aNeedFile)
        if (rSet.GetItemState(nSlot, false) != SfxItemState::UNKNOWN
            && (nTabs == 0 || IsUntitledUrl(aUrl)))
            rSet.DisableItem(nSlot);
    // In observe mode the text cannot change, and a command that would change it is
    // greyed rather than left to refuse when clicked: the greyed item and the
    // "cannot type here" of the status bar have to agree, or the user cannot tell a
    // disabled command from a broken editor.
    const bool bObserving = nTabs != 0 && mxPanel->IsObserveMode();
    static const sal_uInt16 aNeedEditing[] = {
        SID_SAVEDOC,        SID_SCRIBE_SAVEAS,      SID_SCRIBE_SAVEALL,
        SID_SCRIBE_DUPLICATELINE,   SID_SCRIBE_DELETELINE,
        SID_SCRIBE_UPPERCASE,       SID_SCRIBE_LOWERCASE,
        SID_SCRIBE_INVERTCASE,      SID_SCRIBE_TOGGLECOMMENT,
        SID_SCRIBE_MOVELINEUP,      SID_SCRIBE_MOVELINEDOWN,
        SID_SCRIBE_INDENTBLOCK,     SID_SCRIBE_OUTDENTBLOCK,
        SID_SCRIBE_TABTOSPACE,      SID_SCRIBE_SPACETOTAB,
        SID_SCRIBE_REPLACE };
    for (sal_uInt16 nSlot : aNeedEditing)
        if (bObserving && rSet.GetItemState(nSlot, false) != SfxItemState::UNKNOWN)
            rSet.DisableItem(nSlot);
    // The tick is the only way to see, before clicking, that the tab is being
    // observed; the status bar says it too, in the same word, after the language
    // (EditorPanel::LanguageText).
    if (rSet.GetItemState(SID_SCRIBE_OBSERVMODE, false) != SfxItemState::UNKNOWN)
        rSet.Put(SfxBoolItem(SID_SCRIBE_OBSERVMODE, bObserving));
    // Folding is a view command, available in observe mode as well; each of the
    // four is greyed when it would do nothing in the tab that is showing.
    if (nTabs != 0 && mxPanel)
    {
        if (rSet.GetItemState(SID_SCRIBE_FOLD, false) != SfxItemState::UNKNOWN
            && !mxPanel->CanFoldAtCaret())
            rSet.DisableItem(SID_SCRIBE_FOLD);
        if (rSet.GetItemState(SID_SCRIBE_UNFOLD, false) != SfxItemState::UNKNOWN
            && !mxPanel->CanUnfoldAtCaret())
            rSet.DisableItem(SID_SCRIBE_UNFOLD);
        if (rSet.GetItemState(SID_SCRIBE_FOLDALL, false) != SfxItemState::UNKNOWN
            && !mxPanel->HasFoldableBlocks())
            rSet.DisableItem(SID_SCRIBE_FOLDALL);
        if (rSet.GetItemState(SID_SCRIBE_UNFOLDALL, false) != SfxItemState::UNKNOWN
            && !mxPanel->HasFoldedBlocks())
            rSet.DisableItem(SID_SCRIBE_UNFOLDALL);
    }
    if (rSet.GetItemState(SID_SCRIBE_NEXTTAB, false) != SfxItemState::UNKNOWN
        || rSet.GetItemState(SID_SCRIBE_PREVIOUS_TAB, false) != SfxItemState::UNKNOWN)
    {
        if (nTabs < 2)
        {
            rSet.DisableItem(SID_SCRIBE_NEXTTAB);
            rSet.DisableItem(SID_SCRIBE_PREVIOUS_TAB);
        }
    }
    // The two partial ways of closing each have a rule of their own rather than
    // aNeedTab: "all but this one" needs a second tab to close, and "all saved" needs
    // something saved to close.  Both are greyed by their own answer, so neither row is
    // ever clicked into nothing -- which for Close All Saved is the whole point: the
    // tabs it leaves open are exactly the ones the user has not been asked about.
    if (rSet.GetItemState(SID_SCRIBE_CLOSEALLBUT, false) != SfxItemState::UNKNOWN && nTabs < 2)
        rSet.DisableItem(SID_SCRIBE_CLOSEALLBUT);
    if (rSet.GetItemState(SID_SCRIBE_CLOSEALLSAVED, false) != SfxItemState::UNKNOWN
        && mxPanel && mxPanel->SavedTabCount() == 0)
        rSet.DisableItem(SID_SCRIBE_CLOSEALLSAVED);
    // Open Last Closed File has nothing to bring back until a file's tab has
    // been closed; the Recent Files menu greys its own row by the same answer.
    if (rSet.GetItemState(SID_SCRIBE_OPENLASTCLOSED, false) != SfxItemState::UNKNOWN
        && !HasClosedFiles())
        rSet.DisableItem(SID_SCRIBE_OPENLASTCLOSED);
    // Save All has something to write only when a tab has a file behind it; the
    // untitled ones still need the user to name them, which is what the command
    // says when it runs.
    if (rSet.GetItemState(SID_SCRIBE_SAVEALL, false) != SfxItemState::UNKNOWN)
    {
        bool bSaveable = false;
        for (const TabState& rTab : mxPanel->TabStates())
            if (!rTab.bUntitled)
                bSaveable = true;
        if (!bSaveable)
            rSet.DisableItem(SID_SCRIBE_SAVEALL);
    }

    // Run Again has nothing to do again until something has been run.  Run itself needs
    // no tab -- a command does not require a document to exist -- and so is never
    // greyed out for the reasons the list above greys things for.
    if (rSet.GetItemState(SID_SCRIBE_RETRUN, false) != SfxItemState::UNKNOWN
        && RunManager::Get().LastCommandLine().isEmpty())
        rSet.DisableItem(SID_SCRIBE_RETRUN);
    // The tabbed interface: the office builds it out of the file named here, and
    // the answer is whether the window is wearing it -- which is the tick View >
    // User Interface shows.  Asking is also what makes the bar appear the first
    // time, exactly as it does for the office's own modules.
    if (rSet.GetItemState(SID_NOTEBOOKBAR, false) != SfxItemState::UNKNOWN)
        rSet.Put(SfxBoolItem(SID_NOTEBOOKBAR,
                             sfx2::SfxNotebookBar::StateMethod(GetViewFrame().GetBindings(),
                                                               u"modules/Scribe/ui/")));
    // The tick on Run > Output is the pane's own state, and the view frame is the one
    // that knows where its child windows are (starmath answers its command window's
    // state the same way).
    if (rSet.GetItemState(SID_SCRIBE_RUN_OUTPUT, false) != SfxItemState::UNKNOWN)
    {
        bool bVisible = false;
        if (SfxChildWindow* pPane
            = GetViewFrame().GetChildWindow(RunOutputChildWindow::GetChildWindowId()))
            bVisible = pPane->IsVisible();
        rSet.Put(SfxBoolItem(SID_SCRIBE_RUN_OUTPUT, bVisible));
    }

    // Macros.  None of them needs a tab: the recorder catches commands wherever
    // they land, and a macro is a list of commands rather than work on one document.
    // The tick is what tells a user whether a recording is running while they are
    // busy doing it, and the two items that work on the last recording have nothing
    // to work on until there is one -- greyed, rather than answering "nothing to
    // replay" only after being clicked.
    if (rSet.GetItemState(SID_SCRIBE_MACRO_RECORD, false) != SfxItemState::UNKNOWN)
        rSet.Put(SfxBoolItem(SID_SCRIBE_MACRO_RECORD, MacroManager::Get().IsRecording()));
    const bool bHaveRecording = !MacroManager::Get().Last().empty();
    if (!bHaveRecording)
    {
        if (rSet.GetItemState(SID_SCRIBE_MACRO_PLAY, false) != SfxItemState::UNKNOWN)
            rSet.DisableItem(SID_SCRIBE_MACRO_PLAY);
        if (rSet.GetItemState(SID_SCRIBE_MACRO_SAVE, false) != SfxItemState::UNKNOWN)
            rSet.DisableItem(SID_SCRIBE_MACRO_SAVE);
    }

    // The five fields, left to right, the way the original fills its own.  The
    // first says what the text is read as, or -- while it stands over this very
    // tab -- the last thing this window had to say about a command: the original's
    // language field is the bar's free room, which is what makes it the place a
    // sentence can stand without pushing the rest of them along.
    if (rSet.GetItemState(SID_SCRIBE_STATUS_LANGUAGE, false) != SfxItemState::UNKNOWN)
        rSet.Put(SfxStringItem(SID_SCRIBE_STATUS_LANGUAGE,
                               msMessage.isEmpty() || msMessageUrl != aUrl
                                   ? mxPanel->LanguageText()
                                   : msMessage));
    if (rSet.GetItemState(SID_SCRIBE_STATUS_SIZE, false) != SfxItemState::UNKNOWN)
        rSet.Put(SfxStringItem(SID_SCRIBE_STATUS_SIZE, mxPanel->SizeText()));
    if (rSet.GetItemState(SID_SCRIBE_STATUS_POSITION, false) != SfxItemState::UNKNOWN)
        rSet.Put(SfxStringItem(SID_SCRIBE_STATUS_POSITION, mxPanel->PositionText()));
    if (rSet.GetItemState(SID_SCRIBE_STATUS_LINEENDING, false) != SfxItemState::UNKNOWN)
        rSet.Put(SfxStringItem(SID_SCRIBE_STATUS_LINEENDING, mxPanel->LineEndingText()));
    if (rSet.GetItemState(SID_SCRIBE_STATUS_ENCODING, false) != SfxItemState::UNKNOWN)
        rSet.Put(SfxStringItem(SID_SCRIBE_STATUS_ENCODING, mxPanel->CurrentEncoding()));
}

} // namespace scribe

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
