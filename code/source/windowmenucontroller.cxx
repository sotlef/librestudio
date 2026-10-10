/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include <com/sun/star/awt/MenuEvent.hpp>
#include <com/sun/star/awt/MenuItemStyle.hpp>
#include <com/sun/star/awt/XPopupMenu.hpp>
#include <com/sun/star/code/core/theCode.hpp>
#include <com/sun/star/code/document/DocumentState.hpp>
#include <com/sun/star/code/document/XDocument.hpp>
#include <com/sun/star/code/document/XDocumentManager.hpp>
#include <com/sun/star/code/document/theDocumentManager.hpp>
#include <com/sun/star/code/frontend/XEditorHost.hpp>
#include <com/sun/star/code/frontend/XWorkbench.hpp>
#include <com/sun/star/frame/FeatureStateEvent.hpp>
#include <com/sun/star/frame/XFrame.hpp>
#include <com/sun/star/frame/XDispatchProvider.hpp>
#include <com/sun/star/lang/XServiceInfo.hpp>
#include <comphelper/dispatchcommand.hxx>
#include <comphelper/processfactory.hxx>
#include <cppuhelper/supportsservice.hxx>
#include <sal/log.hxx>
#include <svtools/popupmenucontrollerbase.hxx>
#include <toolkit/awt/vclxmenu.hxx>
#include <vcl/menu.hxx>
#include <tools/urlobj.hxx>
#include <vcl/svapp.hxx>

#include <algorithm>
#include <vector>

using namespace css;

namespace
{
/// how many of the open tabs the menu names; the rest are in Windows...
constexpr size_t MaxTabsInMenu = 9;

constexpr OUString CMD_CLOSE = u".uno:CodeCloseTab"_ustr;
constexpr OUString CMD_CLOSEALL = u".uno:CodeCloseAllTabs"_ustr;
constexpr OUString CMD_WINDOWS = u".uno:CodeWindows"_ustr;

/// Window: Close, Close All, then the open tabs (the first nine, the one on
/// show marked), then Windows... for all of them.
class WindowMenuController final : public svt::PopupMenuControllerBase
{
    using svt::PopupMenuControllerBase::disposing;

public:
    explicit WindowMenuController(const uno::Reference<uno::XComponentContext>& xContext)
        : svt::PopupMenuControllerBase(xContext)
    {
    }

    // XServiceInfo
    OUString SAL_CALL getImplementationName() override
    {
        return u"com.sun.star.comp.code.WindowMenuController"_ustr;
    }
    sal_Bool SAL_CALL supportsService(const OUString& rName) override
    {
        return cppu::supportsService(this, rName);
    }
    uno::Sequence<OUString> SAL_CALL getSupportedServiceNames() override
    {
        return { u"com.sun.star.frame.PopupMenuController"_ustr };
    }

    // XStatusListener
    void SAL_CALL statusChanged(const frame::FeatureStateEvent&) override {}

    // XMenuListener
    void SAL_CALL itemSelected(const awt::MenuEvent& rEvent) override;
    void SAL_CALL itemActivated(const awt::MenuEvent&) override
    {
        std::unique_lock aLock(m_aMutex);
        impl_setPopupMenu(aLock);
    }

private:
    void impl_setPopupMenu(std::unique_lock<std::mutex>&) override
    {
        if (m_xPopupMenu.is())
            fill(m_xPopupMenu);
    }
    void fill(const uno::Reference<awt::XPopupMenu>& xMenu);

    static bool IsModified(const OUString& rUrl)
    {
        try
        {
            const auto xDocument
                = code::document::theDocumentManager::get(comphelper::getProcessComponentContext())
                      ->getDocument(rUrl);
            return xDocument.is()
                   && xDocument->getState() == code::document::DocumentState_MODIFIED;
        }
        catch (const uno::Exception&)
        {
            return false;
        }
    }

    static uno::Reference<code::frontend::XEditorHost> Host()
    {
        auto xWorkbench = code::core::theCode::get(comphelper::getProcessComponentContext())->getWorkbench();
        return xWorkbench.is() ? xWorkbench->getEditorHost()
                               : uno::Reference<code::frontend::XEditorHost>();
    }

    // the tabs the entries stand for, in menu order (an entry's id is its index + 1)
    std::vector<OUString> m_aTabs;
};

constexpr sal_Int16 FirstTabId = 10;

void WindowMenuController::fill(const uno::Reference<awt::XPopupMenu>& xMenu)
{
    SolarMutexGuard aGuard;
    resetPopupMenu(xMenu);

    m_aTabs.clear();
    OUString aCurrent;
    if (auto xHost = Host())
    {
        const uno::Sequence<OUString> aTabs = xHost->getOpenTabs();
        m_aTabs.assign(aTabs.begin(), aTabs.end());
        aCurrent = xHost->getCurrentDocumentUrl();
    }
    const bool bTabs = !m_aTabs.empty();

    xMenu->insertItem(1, u"~Close"_ustr, 0, -1);
    xMenu->setCommand(1, CMD_CLOSE);
    xMenu->enableItem(1, bTabs);
    xMenu->insertItem(2, u"Close A~ll"_ustr, 0, -1);
    xMenu->setCommand(2, CMD_CLOSEALL);
    xMenu->enableItem(2, bTabs);

    if (!bTabs)
    {
        // The framework disables a menu in which nothing can be chosen -- and the
        // Qt menu bar never asks a disabled menu again, so it would stay so for
        // good when a tab is opened.  An entry that can be chosen, though it does
        // nothing, keeps the menu alive (as the list of recent projects does).
        xMenu->insertSeparator(-1);
        xMenu->insertItem(4, u"(no open windows)"_ustr,
                          static_cast<sal_Int16>(MenuItemBits::NOSELECT), -1);
    }
    else
    {
        xMenu->insertSeparator(-1);
        for (size_t i = 0; i < std::min(m_aTabs.size(), MaxTabsInMenu); ++i)
        {
            const INetURLObject aUrl(m_aTabs[i]);
            OUString aName = aUrl.GetLastName(INetURLObject::DecodeMechanism::WithCharset);
            // a changed document's name ends in *, as it does in Windows...
            if (IsModified(m_aTabs[i]))
                aName += "*";
            // "1 name", with the number as an accelerator
            const sal_Int16 nId = static_cast<sal_Int16>(FirstTabId + i);
            xMenu->insertItem(nId, "~" + OUString::number(i + 1) + " " + aName,
                              awt::MenuItemStyle::RADIOCHECK, -1);
            xMenu->checkItem(nId, m_aTabs[i] == aCurrent);
            // the whole path as the tip: names alone do not tell two files apart
            OUString aPath = aUrl.getFSysPath(FSysStyle::Detect);
            xMenu->setTipHelpText(nId, aPath.isEmpty() ? m_aTabs[i] : aPath);
        }
    }

    xMenu->insertSeparator(-1);
    xMenu->insertItem(3, u"~Windows..."_ustr, 0, -1);
    xMenu->setCommand(3, CMD_WINDOWS);
    xMenu->enableItem(3, bTabs);
}

void WindowMenuController::itemSelected(const awt::MenuEvent& rEvent)
{
    rtl::Reference<VCLXPopupMenu> xMenu;
    {
        std::unique_lock aLock(m_aMutex);
        xMenu = m_xPopupMenu;
    }
    if (!xMenu.is())
        return;

    try
    {
        const OUString aCommand = xMenu->getCommand(rEvent.MenuId);
        if (!aCommand.isEmpty())
        {
            // Through the frame the menu belongs to: without one the command goes to
            // the desktop's active frame, which our hand-made frame is not.
            uno::Reference<frame::XFrame> xFrame;
            {
                std::unique_lock aLock(m_aMutex);
                xFrame = m_xFrame;
            }
            if (!comphelper::dispatchCommand(aCommand, xFrame, {}))
                SAL_WARN("code", "window menu: nobody takes " << aCommand);
            return;
        }
        if (rEvent.MenuId < FirstTabId)
            return;
        const size_t nIndex = static_cast<size_t>(rEvent.MenuId - FirstTabId);
        if (nIndex < m_aTabs.size())
            if (auto xHost = Host())
                xHost->openDocument(m_aTabs[nIndex]);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "window menu: " << rException.Message);
    }
}
}

extern "C" SAL_DLLPUBLIC_EXPORT uno::XInterface*
com_sun_star_comp_code_WindowMenuController_get_implementation(
    uno::XComponentContext* pContext, uno::Sequence<uno::Any> const&)
{
    return cppu::acquire(new WindowMenuController(pContext));
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
