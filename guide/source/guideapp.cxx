/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <typeinfo>

#ifndef _WIN32
#include <execinfo.h>
#endif

#include <com/sun/star/awt/XWindow2.hpp>
#include <com/sun/star/beans/XPropertySet.hpp>
#include <com/sun/star/frame/Desktop.hpp>
#include <com/sun/star/frame/Frame.hpp>
#include <com/sun/star/frame/XDesktop2.hpp>
#include <com/sun/star/frame/XFrame2.hpp>
#include <com/sun/star/frame/XFramesSupplier.hpp>
#include <com/sun/star/frame/XLayoutManager.hpp>
#include <com/sun/star/frame/XModel3.hpp>
#include <com/sun/star/frame/XSynchronousFrameLoader.hpp>
#include <com/sun/star/lang/XMultiComponentFactory.hpp>
#include <com/sun/star/lang/XMultiServiceFactory.hpp>
#include <comphelper/configuration.hxx>
#include <comphelper/namedvaluecollection.hxx>
#include <comphelper/processfactory.hxx>
#include <cppuhelper/bootstrap.hxx>
#include <officecfg/Office/Common.hxx>
#include <officecfg/Setup.hxx>
#include <osl/file.hxx>
#include <rtl/process.h>
#include <sal/log.hxx>
#include <sfx2/app.hxx>
#include <sfx2/viewfrm.hxx>
#include <toolkit/helper/vclunohelper.hxx>
#include <unotools/bootstrap.hxx>
#include <unotools/configmgr.hxx>
#include <unotools/resmgr.hxx>
#include <vcl/svapp.hxx>
#include <vcl/syswin.hxx>
#include <vcl/timer.hxx>
#include <vcl/vclmain.hxx>
#include <vcl/wrkwin.hxx>

#include "guidedocshell.hxx"
#include "guidepanel.hxx"
#include "guideviewshell.hxx"

using namespace com::sun::star;

namespace
{
void GuideTerminateHandler()
{
    fprintf(stderr, "\n=== LibreStudio Guide: unhandled exception, terminating ===\n");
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
            fprintf(stderr, "type: <unknown>\n");
        }
    }
#ifndef _WIN32
    void* aFrames[64];
    const int nFrames = backtrace(aFrames, sizeof(aFrames) / sizeof(aFrames[0]));
    fprintf(stderr, "--- backtrace (%d frames) ---\n", nFrames);
    backtrace_symbols_fd(aFrames, nFrames, fileno(stderr));
#endif
    fflush(stderr);
    std::abort();
}

OUString GuideReplaceStringHookProc(const OUString& rStr)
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
        const static OUString sOOOVendor(utl::ConfigManager::getVendor());
        sRet = sRet.replaceAll("%OOOVENDOR", sOOOVendor);
    }
    return sRet;
}

OUString FirstCommandLineFile()
{
    const sal_uInt32 nCount = rtl_getAppCommandArgCount();
    for (sal_uInt32 i = 0; i < nCount; ++i)
    {
        rtl_uString* pArg = nullptr;
        if (rtl_getAppCommandArg(i, &pArg) != osl_Process_E_None || !pArg)
            continue;
        const OUString aArg(pArg);
        if (aArg.isEmpty() || aArg[0] == u'-')
            continue;
        OUString aUrl;
        if (aArg.indexOf(u"://"_ustr) != -1)
            aUrl = aArg;
        else if (osl::FileBase::getFileURLFromSystemPath(aArg, aUrl) != osl::FileBase::E_None)
            aUrl.clear();
        if (!aUrl.isEmpty())
            return aUrl;
    }
    return OUString();
}

class GuideApplication : public Application
{
public:
    virtual void Init() override;
    virtual int Main() override;

private:
    DECL_LINK(StartupHdl, Timer*, void);
    DECL_LINK(MainWindowCloseHdl, SystemWindow&, void);

    Timer m_aStartupTimer{ "guide::GuideApplication" };
    int mnExitCode = EXIT_SUCCESS;
};
}

void GuideApplication::Init()
{
    std::set_terminate(&GuideTerminateHandler);
    Translate::SetReadStringHook(&GuideReplaceStringHookProc);
    uno::Reference<uno::XComponentContext> xContext
        = cppu::defaultBootstrap_InitialComponentContext();
    uno::Reference<lang::XMultiComponentFactory> xFactory = xContext->getServiceManager();
    uno::Reference<lang::XMultiServiceFactory> xSFactory(xFactory, uno::UNO_QUERY_THROW);
    comphelper::setProcessServiceFactory(xSFactory);
}

int GuideApplication::Main()
{
    VclPtr<WorkWindow> xMainWindow;
    try
    {
        SfxApplication::GetOrCreate();
        {
            auto xBatch = comphelper::ConfigurationChanges::create();
            officecfg::Office::Common::Misc::ShowTipOfTheDay::set(false, xBatch);
            officecfg::Setup::Product::WhatsNew::set(false, xBatch);
            xBatch->commit();
        }

        guide::DocShell::RegisterInterface();
        guide::Shell::RegisterFactory(GUIDE_INTERFACE_VIEWSH);
        guide::Shell::RegisterInterface();
        guide::DocShell::Factory().SetDocumentServiceName(
            u"com.sun.star.guide.TextDocument"_ustr);

        xMainWindow = VclPtr<WorkWindow>::Create(nullptr,
            WB_APP | WB_STDWORK | WB_SIZEABLE | WB_CLOSEABLE | WB_CLIPCHILDREN);
        xMainWindow->SetText(u"LibreStudio Guide"_ustr);
        xMainWindow->SetSizePixel(Size(1000, 700));
        xMainWindow->Show();

        uno::Reference<awt::XWindow2> xWin(
            VCLUnoHelper::GetInterface(xMainWindow.get()), uno::UNO_QUERY_THROW);
        uno::Reference<frame::XFrame2> xFrame(frame::Frame::create(
            comphelper::getProcessComponentContext()));
        xFrame->initialize(xWin);

        const uno::Reference<frame::XFramesSupplier> xDesktop(
            frame::Desktop::create(comphelper::getProcessComponentContext()), uno::UNO_QUERY_THROW);
        xDesktop->getFrames()->append(uno::Reference<frame::XFrame>(xFrame, uno::UNO_QUERY_THROW));

        rtl::Reference<SfxObjectShell> xDocShell = new guide::DocShell();
        xDocShell->DoInitNew(SfxNewDocumentMacros::Allow);
        xDocShell->SetModified(false);

        uno::Reference<frame::XSynchronousFrameLoader> xLoader(
            comphelper::getProcessComponentContext()->getServiceManager()->createInstanceWithContext(
                u"com.sun.star.comp.office.FrameLoader"_ustr,
                comphelper::getProcessComponentContext()),
            uno::UNO_QUERY_THROW);
        comphelper::NamedValueCollection aLoadArgs;
        aLoadArgs.put(u"Model"_ustr, xDocShell->GetModel());
        aLoadArgs.put(u"URL"_ustr, u"private:factory/sguide"_ustr);
        xLoader->load(aLoadArgs.getPropertyValues(),
                      uno::Reference<frame::XFrame>(xFrame, uno::UNO_QUERY_THROW));

        SfxViewFrame* pViewFrame = SfxViewFrame::GetFirst(xDocShell.get(), false);
        if (pViewFrame)
            pViewFrame->GetFrame().AppearWithUpdate();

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
            SAL_WARN("guide", "cannot hide the menu bar close button: " << rException.Message);
        }

        if (pViewFrame)
            if (SfxViewShell* pShell = pViewFrame->GetViewShell())
                pShell->BroadcastContextForActivation(true);

        xMainWindow->SetIcon(ICON_TEXT_EDITOR);

        if (!guide::Shell::Current())
            throw std::runtime_error("the editor window was not built");

        m_aStartupTimer.SetInvokeHandler(LINK(this, GuideApplication, StartupHdl));
        m_aStartupTimer.SetTimeout(10);
        m_aStartupTimer.Start();

        xMainWindow->SetCloseHdl(LINK(this, GuideApplication, MainWindowCloseHdl));
        Execute();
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

IMPL_LINK_NOARG(GuideApplication, MainWindowCloseHdl, SystemWindow&, void)
{
    try
    {
        uno::Reference<frame::XDesktop2> xDesktop(
            frame::Desktop::create(comphelper::getProcessComponentContext()));
        xDesktop->terminate();
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("guide", "closing the window: " << rException.Message);
    }
}

IMPL_LINK_NOARG(GuideApplication, StartupHdl, Timer*, void)
{
    guide::Shell* pShell = guide::Shell::Current();
    if (!pShell)
        return;
    const OUString aFile = FirstCommandLineFile();
    if (!aFile.isEmpty())
        pShell->OpenProject(aFile);
    else
        pShell->NewProject();
    pShell->Panel().FocusEditor();
}

void vclmain::createApplication() { static GuideApplication aApp; }

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
