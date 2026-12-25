/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

/*
 * =======================================================================
 * LibreStudio Scribe -- a text editor with tabs, in this tree's own
 * technology: the editor widget, the document manager and the semantic-token
 * service of "Code" (code/), around a shell of its own instead of an IDE's.
 *
 * The skeleton is code/source/codeapp.cxx's, and for the same reasons: the
 * sfx2/framework machinery is real here, so an SfxObjectShell/SfxViewShell pair
 * is built by hand and handed to the standard office FrameLoader with an
 * already-built model -- the pattern basctl's SID_BASICIDE_APPEAR uses
 * (sfx2/source/appl/appserv.cxx) -- rather than through the generic
 * private:factory/sscribe -> UNO-service resolution, which would make the
 * shells dlopen()able components.  So "scribe" is a plain executable with no
 * .component file, exactly like "code".
 *
 * What "Code" does around that and Scribe does not: a start window, projects,
 * the sidebar, the Output dock, the workbench front-end the build and debug
 * services reach the user through.  What it has instead is one thing, and it is
 * the reason this application exists: scribe/source/session.cxx, which is why
 * closing Scribe never asks about unsaved files and never loses them either.
 * =======================================================================
 */

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <typeinfo>
#include <vector>

#ifndef _WIN32
#include <execinfo.h>
#endif

#include <com/sun/star/awt/XWindow2.hpp>
#include <com/sun/star/beans/XPropertySet.hpp>
#include <com/sun/star/code/semantic/theSemanticTokenController.hpp>
#include <com/sun/star/frame/Desktop.hpp>
#include <com/sun/star/frame/Frame.hpp>
#include <com/sun/star/frame/XFramesSupplier.hpp>
#include <com/sun/star/frame/XDesktop2.hpp>
#include <com/sun/star/frame/XFrame2.hpp>
#include <com/sun/star/frame/XLayoutManager.hpp>
#include <com/sun/star/frame/XModel3.hpp>
#include <com/sun/star/frame/XSynchronousFrameLoader.hpp>
#include <com/sun/star/lang/EventObject.hpp>
#include <com/sun/star/lang/XEventListener.hpp>
#include <com/sun/star/lang/XMultiComponentFactory.hpp>
#include <com/sun/star/lang/XMultiServiceFactory.hpp>
#include <comphelper/configuration.hxx>
#include <comphelper/namedvaluecollection.hxx>
#include <comphelper/processfactory.hxx>
#include <cppuhelper/bootstrap.hxx>
#include <cppuhelper/implbase.hxx>
#include <officecfg/Office/Common.hxx>
#include <officecfg/Setup.hxx>
#include <osl/file.hxx>
#include <osl/thread.h>
#include <rtl/process.h>
#include <rtl/ustring.hxx>
#include <sal/log.hxx>
#include <sfx2/app.hxx>
#include <sfx2/viewfrm.hxx>
#include <sfx2/viewsh.hxx>
#include <toolkit/helper/vclunohelper.hxx>
#include <unotools/bootstrap.hxx>
#include <unotools/configmgr.hxx>
#include <unotools/resmgr.hxx>
#include <vcl/svapp.hxx>
#include <vcl/timer.hxx>
#include <vcl/vclmain.hxx>
#include <vcl/wrkwin.hxx>

#include "editpanel.hxx"
#include "ifaceids.hxx"
#include "languages.hxx"
#include "runoutputwindow.hxx" // so that the Output pane can be registered below
#include "scribedocshell.hxx"
#include "scribeviewshell.hxx"
#include "session.hxx"
#include "settings.hxx"

using namespace com::sun::star;

// Plain "code::" would be ambiguous with this using-declaration in scope, which
// is why the com::sun::star::code names below go through css:: -- the same split
// code/source/codeviewshell.cxx makes.
namespace css = com::sun::star;

namespace
{
// See CodeApplication in code/source/codeapp.cxx: without a handler of our own
// an uncaught UNO exception escaping VCL's event dispatch ends as a bare
// "terminate called after throwing an instance of 'X'", with no message.
void ScribeTerminateHandler()
{
    fprintf(stderr, "\n=== LibreStudio Scribe: unhandled exception, terminating ===\n");
    if (std::exception_ptr eptr = std::current_exception())
    {
        try
        {
            std::rethrow_exception(eptr);
        }
        catch (const uno::Exception& e)
        {
            fprintf(stderr, "type: %s\nmessage: %s\n", typeid(e).name(),
                    OUStringToOString(e.Message, osl_getThreadTextEncoding()).getStr());
        }
        catch (const std::exception& e)
        {
            fprintf(stderr, "type: %s\nmessage: %s\n", typeid(e).name(), e.what());
        }
        catch (...)
        {
            fprintf(stderr, "type: <unknown, neither css::uno::Exception nor std::exception>\n");
        }
    }
    else
    {
        fprintf(stderr, "(std::terminate called with no active exception)\n");
    }

#ifndef _WIN32
    void* aFrames[64];
    const int nFrames = backtrace(aFrames, sizeof(aFrames) / sizeof(aFrames[0]));
    fprintf(stderr, "--- backtrace (%d frames) ---\n", nFrames);
    backtrace_symbols_fd(aFrames, nFrames, fileno(stderr));
    fflush(stderr);
#endif

    std::abort();
}

// %PRODUCTNAME% and friends in .ui files stay literal unless something installs
// a Translate hook; desktop::Desktop does that for soffice.bin, which this
// process does not link.  Same substitution as code/source/codeapp.cxx's.
OUString ScribeReplaceStringHookProc(const OUString& rStr)
{
    const static OUString sBuildId(utl::Bootstrap::getBuildIdData(u"development"_ustr)),
        sBrandName(utl::ConfigManager::getProductName()),
        sVersion(utl::ConfigManager::getProductVersion()),
        sAboutBoxVersion(utl::ConfigManager::getAboutBoxProductVersion()),
        sAboutBoxVersionSuffix(utl::ConfigManager::getAboutBoxProductVersionSuffix()),
        sExtension(utl::ConfigManager::getProductExtension());

    OUString sRet(rStr);
    if (sRet.indexOf("%PRODUCT") != -1 || sRet.indexOf("%ABOUTBOX") != -1)
    {
        sRet = sRet.replaceAll("%PRODUCTNAME", sBrandName);
        sRet = sRet.replaceAll("%PRODUCTVERSION", sVersion);
        sRet = sRet.replaceAll("%BUILDID", sBuildId);
        sRet = sRet.replaceAll("%ABOUTBOXPRODUCTVERSIONSUFFIX", sAboutBoxVersionSuffix);
        sRet = sRet.replaceAll("%ABOUTBOXPRODUCTVERSION", sAboutBoxVersion);
        sRet = sRet.replaceAll("%PRODUCTEXTENSION", sExtension);
    }
    if (sRet.indexOf("%OOOVENDOR") != -1)
    {
        const static OUString sOOOVendor = utl::ConfigManager::getVendor();
        sRet = sRet.replaceAll("%OOOVENDOR", sOOOVendor);
    }
    return sRet;
}

/// What `-n` or `-c` asked for: the 1-based line and column to stand at, 0 for
/// "not asked for".  Only the attached form counts -- "-n42" -- because that is the
/// form a user types from memory, and because a bare "-n" or a "-n42x" would
/// otherwise eat the argument after it, which may well be the next file name.
sal_Int32 PositionSwitchOf(const OUString& rArg, sal_Unicode cLetter)
{
    if (rArg.getLength() < 3 || rArg[0] != u'-' || rArg[1] != cLetter)
        return 0;
    const OUString aDigits = rArg.copy(2);
    for (sal_Int32 i = 0; i < aDigits.getLength(); ++i)
    {
        if (aDigits[i] < u'0' || aDigits[i] > u'9')
            return 0;
    }
    return aDigits.toInt32();
}

/// What the command line asked for: the files to open, and the place to stand in the
/// last of them.  A tabbed text editor opens what it is given -- "scribe notes.txt
/// todo.md" -- and jumps to "-n<line>", the familiar form of the two; "-c<column>"
/// is Scribe's own, added because the thing a user is given to jump to is usually a
/// compiler or linter message, which names a line *and* a column, and a jump that
/// lands at the line's start still leaves the reading to the user.
struct CommandLineRequest
{
    std::vector<OUString> aFiles;
    sal_Int32 nLine = 0;   // 1-based; 0: nobody asked
    sal_Int32 nColumn = 0; // 1-based; 0: the start of the line
};

CommandLineRequest CommandLineArgs()
{
    CommandLineRequest aRequest;
    // Index 0 is the first argument after the program name, not the program
    // itself: osl_getCommandArg hands out m_ppArgs[nArg + 1] and
    // osl_getCommandArgCount hands back m_nCount - 1 (sal/osl/unx/
    // process_impl.cxx), and rtl/rtl/cmdargs.cxx has already dropped the -env:
    // switches from that list. Starting at 1 here lost the first file name.
    const sal_uInt32 nCount = rtl_getAppCommandArgCount();
    for (sal_uInt32 i = 0; i < nCount; ++i)
    {
        rtl_uString* pArg = nullptr;
        if (rtl_getAppCommandArg(i, &pArg) != osl_Process_E_None || !pArg)
        {
            if (pArg)
                rtl_uString_release(pArg);
            continue;
        }
        const OUString aArg(pArg); // takes over the reference
        if (aArg.isEmpty())
            continue;
        if (const sal_Int32 nLine = PositionSwitchOf(aArg, u'n'))
            aRequest.nLine = nLine;
        else if (const sal_Int32 nColumn = PositionSwitchOf(aArg, u'c'))
            aRequest.nColumn = nColumn;
        else if (aArg[0] == u'-')
            continue; // some other switch, ours or the toolkit's -- not a file
        else
        {
            OUString aUrl;
            if (aArg.indexOf(u"://"_ustr) != -1)
                aUrl = aArg; // already a URL (a file manager passes one)
            else if (osl::FileBase::getFileURLFromSystemPath(aArg, aUrl)
                     != osl::FileBase::E_None)
                aUrl.clear();
            if (!aUrl.isEmpty())
                aRequest.aFiles.push_back(aUrl);
        }
    }
    return aRequest;
}

class MainWindowGeometryListener final : public cppu::WeakImplHelper<css::lang::XEventListener>
{
public:
    explicit MainWindowGeometryListener(WorkWindow& rWindow)
        : m_pWindow(&rWindow)
    {
    }

    void SAL_CALL disposing(const css::lang::EventObject&) override
    {
        if (!m_pWindow)
            return;
        if (!m_pWindow->isDisposed())
            ::code::Settings::SaveMainWindow(*m_pWindow, u"main"_ustr);
        m_pWindow.reset();
    }

private:
    VclPtr<WorkWindow> m_pWindow;
};

class ScribeApplication : public Application
{
public:
    virtual void Init() override;
    virtual int Main() override;

private:
    // Opening the tabs waits for the main loop.  SessionKeeper::Restore() can ask
    // the user which of two texts is theirs, and a dialog run before Execute()
    // starts never gets a window on screen: the application sits in its own
    // event loop behind a grey window and looks hung (which is what it did here
    // until this was deferred -- the same reason code/source/codeapp.cxx
    // dispatches its own startup commands with SfxCallMode::ASYNCHRON).
    DECL_LINK(StartupHdl, Timer*, void);
    DECL_LINK(MainWindowCloseHdl, SystemWindow&, void);

    Timer m_aStartupTimer{ "scribe::ScribeApplication" };
    int mnExitCode = EXIT_SUCCESS;
};
}

void ScribeApplication::Init()
{
    std::set_terminate(&ScribeTerminateHandler);
    Translate::SetReadStringHook(&ScribeReplaceStringHookProc);

    // vclplug_qt6 keeps native welding of InterimItemWindow content behind this
    // variable, and without it weld::MDI -- the tab strip the whole window is
    // built out of -- is a stub and the editor area is empty under Qt.  See
    // code/source/codeapp.cxx's comment for the details and for why 0 (do not
    // overwrite what the user set) is the right flag.
#ifndef _WIN32
    setenv("SAL_VCL_QT_USE_WELDED_WIDGETS", "1", 0);
#endif

    uno::Reference<uno::XComponentContext> xContext
        = cppu::defaultBootstrap_InitialComponentContext();
    uno::Reference<lang::XMultiComponentFactory> xFactory = xContext->getServiceManager();
    uno::Reference<lang::XMultiServiceFactory> xSFactory(xFactory, uno::UNO_QUERY_THROW);
    comphelper::setProcessServiceFactory(xSFactory);
}

int ScribeApplication::Main()
{
    VclPtr<WorkWindow> xMainWindow;

    try
    {
        SfxApplication::GetOrCreate();

        // Both of these are only about not being bothered: SfxViewFrame shows a
        // "Welcome to %PRODUCTNAME%!" wizard when the profile has no previous
        // version marker, which on a profile this app may never have written
        // before means every run.  Same two settings, same reasoning as
        // code/source/codeapp.cxx.
        {
            auto xBatch = comphelper::ConfigurationChanges::create();
            officecfg::Office::Common::Misc::ShowTipOfTheDay::set(false, xBatch);
            officecfg::Setup::Product::WhatsNew::set(false, xBatch);
            xBatch->commit();
        }

        // The registrations code/source/codeapp.cxx explains at length: the two
        // shells' interfaces, the view factory the FrameLoader instantiates, and
        // the service name the model reports -- framework's
        // ModuleManager::identify() matches that against the officecfg Setup.xcu
        // node, which is also what picks Scribe's own uiconfig menus and command
        // labels.
        scribe::DocShell::RegisterInterface();
        scribe::Shell::RegisterFactory(SCRIBE_INTERFACE_VIEWSH);
        scribe::Shell::RegisterInterface();
        scribe::DocShell::Factory().SetDocumentServiceName(
            u"com.sun.star.scribe.TextDocument"_ustr);

        // Makes the Output pane known to the application, alongside the view shell's own
        // RegisterChildWindow of it (scribeviewshell.cxx), which is what lets a view of
        // this shell have one.  bVisible=false rather than "Code"'s true: a text editor
        // that opens with a printout pane taking a fifth of the window has answered a
        // question nobody asked -- the pane appears when a command is run, and Run >
        // Output shows and hides it from then on.
        scribe::RunOutputChildWindow::RegisterChildWindow(false, nullptr);

        // The highlighting.  "Code" gets its tokens from a plugin per MIME type
        // (libclang for C and C++); Scribe has one provider of its own, in this
        // process, that reads a language out of the file's extension and
        // recognises the words of it (scribe/source/languages.cxx).  The
        // controller is the service the editor already asks, so nothing in the
        // editor has to know the difference.
        try
        {
            const uno::Reference<uno::XComponentContext> xContext
                = comphelper::getProcessComponentContext();
            css::code::semantic::theSemanticTokenController::get(xContext)
                ->registerProvider(scribe::createLexicalTokenProvider());
        }
        catch (const uno::Exception& rException)
        {
            // Without it the editor still works, in one colour.
            SAL_WARN("scribe", "no highlighting: " << rException.Message);
        }

        xMainWindow = VclPtr<WorkWindow>::Create(nullptr,
            WB_APP | WB_STDWORK | WB_SIZEABLE | WB_CLOSEABLE | WB_CLIPCHILDREN);
        xMainWindow->SetText(u"LibreStudio Scribe"_ustr);
        xMainWindow->SetSizePixel(Size(900, 640));
        ::code::Settings::RestoreMainWindow(*xMainWindow, u"main"_ustr);

        // Visible before Frame::initListeners() latches m_bParentWindowVisible,
        // or the LayoutManager silently builds no menu, toolbar or status bar at
        // all -- code/source/codeapp.cxx has the trace of why.
        xMainWindow->Show();

        uno::Reference<awt::XWindow2> xWin(
            VCLUnoHelper::GetInterface(xMainWindow.get()), uno::UNO_QUERY_THROW);
        uno::Reference<uno::XComponentContext> xContext(
            comphelper::getProcessComponentContext());

        uno::Reference<frame::XFrame2> xFrame(frame::Frame::create(xContext));
        xFrame->initialize(xWin);

        // Put the frame in the desktop's frame tree, which is what every window the
        // office itself opens gets and nobody gives a frame built here
        // (framework/source/services/taskcreatorsrv.cxx, implts_createFrame: create,
        // initialize, then the parent container's append -- "the property
        // creator/parent will be set on the new putted frame automatically").  The
        // creator is what activation walks up to: when this window is activated,
        // XFrameImpl::windowActivated calls activate(), which hands the parent
        // setActiveFrame() and so makes this the desktop's active frame -- and
        // SfxBaseController, listening for that frame action, makes the view frame
        // the current one.  Until then SfxViewFrame::Current() is null here, and
        // plenty of the office -- the interface mode among it -- asks that.
        //
        // Nothing here asks for the activation itself.  activate() only does
        // anything while the frame is still inactive, and it is the window that is
        // activated later, once the controller is listening; asking first would move
        // the frame to its focused state with nobody to tell, and the activation
        // that matters would then find nothing left to do.  The office's own task
        // creator appends and stops, and the window brings the activation.
        const uno::Reference<frame::XFramesSupplier> xDesktop(
            frame::Desktop::create(xContext), uno::UNO_QUERY_THROW);
        xDesktop->getFrames()->append(uno::Reference<frame::XFrame>(xFrame, uno::UNO_QUERY_THROW));

        rtl::Reference<SfxObjectShell> xDocShell = new scribe::DocShell();
        xDocShell->DoInitNew(SfxNewDocumentMacros::Allow);
        xDocShell->SetModified(false);

        uno::Reference<frame::XSynchronousFrameLoader> xLoader(
            xContext->getServiceManager()->createInstanceWithContext(
                u"com.sun.star.comp.office.FrameLoader"_ustr, xContext),
            uno::UNO_QUERY_THROW);

        comphelper::NamedValueCollection aLoadArgs;
        aLoadArgs.put(u"Model"_ustr, xDocShell->GetModel());
        aLoadArgs.put(u"URL"_ustr, u"private:factory/sscribe"_ustr);

        uno::Reference<frame::XFrame> xFrameBase(xFrame, uno::UNO_QUERY_THROW);
        xLoader->load(aLoadArgs.getPropertyValues(), xFrameBase);

        // AppearWithUpdate(), not Appear(): the menu bar and the rest are made
        // inside SfxDispatcher::Update_Impl(), which the activation cascade a
        // Desktop-mediated load runs never happens for a hand-built Frame.
        SfxViewFrame* pViewFrame = SfxViewFrame::GetFirst(xDocShell.get(), false);
        if (pViewFrame)
            pViewFrame->GetFrame().AppearWithUpdate();

        // The framework's menu-bar closer is the office's way back to the start
        // centre: it puts a close button at the right of the menu bar of the only
        // visible frame and dispatches .uno:CloseWin, which in Scribe's single
        // window ends the whole application.  Scribe has tabs and no start
        // centre, so switch that button off for its layout manager.
        try
        {
            uno::Reference<frame::XLayoutManager> xLayoutManager(
                xFrame->getLayoutManager(), uno::UNO_QUERY);
            if (xLayoutManager.is())
            {
                uno::Reference<beans::XPropertySet> xLayoutProps(
                    xLayoutManager, uno::UNO_QUERY_THROW);
                xLayoutProps->setPropertyValue(u"MenuBarCloser"_ustr, uno::Any(false));
            }
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("scribe", "cannot hide the menu bar close button: " << rException.Message);
        }

        // What this window's user interface works on, said to the office -- the one
        // announcement of it this window ever makes, made here because that is where
        // the frame has the controller the announcement is carried by: with no
        // controller on the frame the broadcaster returns without remembering
        // anything (sfx2/source/sidebar/ContextChangeBroadcaster.cxx), and the
        // SfxShell::Activate() that says it for every office window never happens
        // for a hand-built one (codeapp.cxx carries the trace of the run that
        // measured it).  What the office has remembered is what it hands a ribbon
        // when the ribbon starts listening
        // (addContextChangeEventListener,
        // framework/source/services/ContextChangeEventMultiplexer.cxx), and a ribbon
        // listening with nothing remembered gets an empty one, which no page of it
        // answers -- so it takes the pages that answer the default context in turn
        // and stops at the last of them (NotebookbarTabControlBase::SetContext,
        // vcl/source/control/tabctrl.cxx).  Measured on a live run: Code, which says
        // this after its load, opens its ribbon on its first page; Scribe, whose only
        // announcement was its Shell's constructor, opened on Macros.
        if (pViewFrame)
        {
            if (SfxViewShell* pScribeShell = pViewFrame->GetViewShell())
                pScribeShell->BroadcastContextForActivation(true);
        }

        // The icon of the application, which the window manager draws in the title
        // bar and the task bar.  It is asked for after the load and not next to the
        // SetText() above, because framework puts one of its own there first:
        // XFrameImpl::setController() ends with implts_setIconOnWindow(), which asks
        // the controller for an IconId property and the loaded model for its module,
        // and hands WorkWindow::SetIcon() a 0 -- the start centre's icon -- when
        // neither answers, as neither does here (the ooSetupFactoryIcon that
        // property stands for is read by TitleBarUpdate, which framework installs
        // only inside TaskCreatorService::implts_establishTitleBarUpdate).  This
        // window keeps one controller for its whole life -- its tabs are pages of
        // the panel, not views of the frame -- so nothing resets it again later.
        xMainWindow->SetIcon(ICON_TEXT_EDITOR);

        scribe::Shell* pShell = scribe::Shell::Current();
        if (!pShell)
            throw std::runtime_error("the editor window was not built");

        // What the last run left and what this one was asked for is opened by
        // StartupHdl, once Execute() is dispatching; see its comment.
        m_aStartupTimer.SetInvokeHandler(LINK(this, ScribeApplication, StartupHdl));
        m_aStartupTimer.SetTimeout(10);
        m_aStartupTimer.Start();

        // Closing the window takes the same termination path as File > Exit:
        // the default WorkWindow::Close only posts Application::Quit(), while
        // the .uno:CloseFrame it asks the frame for arrives later, so the loop
        // would end before the frame is closed and the window would already be
        // hidden by then.
        xMainWindow->SetCloseHdl(LINK(this, ScribeApplication, MainWindowCloseHdl));

        // Quit disposes the frame and with it the container window before
        // Execute() returns; the frame's dispose event still reaches this
        // window whole and visible, which its state can no longer be read from
        // once the container window is on its way out.
        xFrame->addEventListener(
            uno::Reference<css::lang::XEventListener>(
                new MainWindowGeometryListener(*xMainWindow)));

        Execute();

        // The session is written by the shell that owns it, in its own
        // destructor: by the time Execute() returns the view shell may already
        // be gone with the frame, and the tabs it reads are in it.
        xDocShell->DoClose();
        xMainWindow.disposeAndClear();
    }
    catch (const uno::Exception& e)
    {
        fprintf(stderr, "fatal error [%s]: %s\n", typeid(e).name(),
                OUStringToOString(e.Message, osl_getThreadTextEncoding()).getStr());
        mnExitCode = EXIT_FAILURE;
    }
    catch (const std::exception& e)
    {
        fprintf(stderr, "fatal error: %s\n", e.what());
        mnExitCode = EXIT_FAILURE;
    }

    return mnExitCode;
}

IMPL_LINK_NOARG(ScribeApplication, MainWindowCloseHdl, SystemWindow&, void)
{
    try
    {
        uno::Reference<frame::XDesktop2> xDesktop(
            frame::Desktop::create(comphelper::getProcessComponentContext()));
        xDesktop->terminate();
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "closing the window: " << rException.Message);
    }
}

IMPL_LINK_NOARG(ScribeApplication, StartupHdl, Timer*, void)
{
    // The window can already be gone when this fires (a quit keystroke that
    // beats the timer); there is then nothing to put tabs into.
    scribe::Shell* pShell = scribe::Shell::Current();
    if (!pShell)
        return;

    // What the last run left, then what this one was asked for: a tabbed editor
    // restores its session and opens the command-line files on top of it,
    // rather than one instead of the other.
    const bool bRestored = pShell->Session().Restore();
    const CommandLineRequest aRequest = CommandLineArgs();
    if (!aRequest.aFiles.empty())
    {
        if (const sal_Int32 nFailed = pShell->ShowFiles(aRequest.aFiles))
            SAL_WARN("scribe", nFailed << " of the files named on the command line cannot be opened");
    }
    // The place named on the command line is the place in the last file named, which
    // is the tab ShowFiles leaves showing.  Asked for about a file that could not be
    // opened, it asks about nothing: with no tab there is nothing to stand in, and the
    // failure above is the sentence the user needs, not a second one about a caret.
    if (aRequest.nLine > 0)
        pShell->Panel().ShowPosition(aRequest.nLine, aRequest.nColumn > 0 ? aRequest.nColumn : 1);
    if (bRestored)
        pShell->Panel().FocusEditor();
    else if (pShell->Panel().TabCount() == 0 && aRequest.aFiles.empty())
        // The first thing a user of a tabbed editor does is press Ctrl+N and start
        // typing; that has to work from the first run, with nothing to restore.
        pShell->Panel().NewUntitled();
}

void vclmain::createApplication()
{
    static ScribeApplication aApp;
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
