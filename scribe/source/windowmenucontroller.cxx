/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

// Window: Close, Close All, the tabs themselves, and Windows... for all of them.
//
// Why a controller and not a list in menubar.xml: a tab is not a command, and the
// menu has one row per tab the user happens to have open, marked with the one they
// are looking at.  The office's own WindowListMenuController cannot do it either:
// it lists the desktop's frames, and Scribe's tabs are pages of one window rather
// than windows of their own.
//
// Modelled on code/source/windowmenucontroller.cxx, which is this tree's answer to
// the same menu, and it differs from that one place on purpose: the tabs are asked
// of the panel through scribe::TabAccess rather than of an XEditorHost, because a
// Scribe tab strip lives inside the executable and the back end knows nothing about
// it (see scribe/source/appstate.hxx for why that has to be a function pointer).

#include "appstate.hxx"

#include <com/sun/star/awt/MenuItemStyle.hpp>
#include <com/sun/star/awt/MenuEvent.hpp>
#include <com/sun/star/awt/XPopupMenu.hpp>
#include <com/sun/star/frame/FeatureStateEvent.hpp>
#include <com/sun/star/frame/XFrame.hpp>
#include <comphelper/dispatchcommand.hxx>
#include <comphelper/processfactory.hxx>
#include <cppuhelper/supportsservice.hxx>
#include <sal/log.hxx>
#include <svtools/popupmenucontrollerbase.hxx>
#include <toolkit/awt/vclxmenu.hxx>
#include <tools/urlobj.hxx>
#include <vcl/menu.hxx>
#include <vcl/svapp.hxx>

#include <algorithm>
#include <vector>

using namespace css;

namespace
{
/// How many of the open tabs the menu names; the rest are in Windows...  The same
/// number "Code" settled on: the rows carry ~1..~9 as their keys, and a tenth row
/// would be named and keyed by nothing.
constexpr size_t MaxTabsInMenu = 9;

constexpr sal_Int16 ID_CLOSE = 1;
constexpr sal_Int16 ID_CLOSEALL = 2;
constexpr sal_Int16 ID_WINDOWS = 3;
constexpr sal_Int16 FirstTabId = 10;

constexpr OUString CMD_CLOSE = u".uno:ScribeCloseTab"_ustr;
constexpr OUString CMD_CLOSEALL = u".uno:ScribeCloseAllTabs"_ustr;
constexpr OUString CMD_WINDOWS = u".uno:ScribeWindows"_ustr;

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
        return u"com.sun.star.comp.scribe.WindowMenuController"_ustr;
    }
    sal_Bool SAL_CALL supportsService(const OUString& rName) override
    {
        return cppu::supportsService(this, rName);
    }
    uno::Sequence<OUString> SAL_CALL getSupportedServiceNames() override
    {
        return { u"com.sun.star.frame.PopupMenuController"_ustr };
    }

    // XStatusListener.  The menu follows the tabs rather than a command state, and
    // it is rebuilt when it opens -- the only moment its rows could be wrong.
    void SAL_CALL statusChanged(const frame::FeatureStateEvent&) override {}

    // XMenuListener
    void SAL_CALL itemSelected(const awt::MenuEvent& rEvent) override;
    void SAL_CALL itemActivated(const awt::MenuEvent&) override
    {
        std::unique_lock aLock(m_aMutex);
        impl_setPopupMenu(aLock);
    }

private:
    void impl_setPopupMenu(std::unique_lock<std::mutex>& rGuard) override
    {
        if (m_xPopupMenu.is())
            fill(m_xPopupMenu);
    }
    void fill(const uno::Reference<awt::XPopupMenu>& xMenu);

    /// the tabs the rows stand for, in the order of the strip (a row's id is its
    /// index plus FirstTabId)
    std::vector<scribe::TabEntry> m_aTabs;
};

void WindowMenuController::fill(const uno::Reference<awt::XPopupMenu>& xMenu)
{
    SolarMutexGuard aGuard;
    resetPopupMenu(xMenu);
    m_aTabs.clear();

    if (const scribe::TabAccess* pAccess = scribe::GetTabAccess())
        if (pAccess->mpList)
            m_aTabs = pAccess->mpList(pAccess->mpPanel);

    const bool bTabs = !m_aTabs.empty();
    const OUString aCurrent = scribe::CurrentTabUrl();

    xMenu->insertItem(ID_CLOSE, u"~Close"_ustr, 0, -1);
    xMenu->setCommand(ID_CLOSE, CMD_CLOSE);
    xMenu->enableItem(ID_CLOSE, bTabs);
    xMenu->insertItem(ID_CLOSEALL, u"Close A~ll"_ustr, 0, -1);
    xMenu->setCommand(ID_CLOSEALL, CMD_CLOSEALL);
    xMenu->enableItem(ID_CLOSEALL, bTabs);

    if (!bTabs)
    {
        // The framework disables a menu in which nothing can be chosen -- and the
        // menu bar never asks a disabled menu again, so it would stay disabled for
        // good once a tab was opened.  A row that can be chosen, though it does
        // nothing, keeps the menu alive ("Code" has the same row for the same
        // reason, and a popup here could not grey anything out instead: it hides
        // what it greys and answers with a row of its own).
        xMenu->insertSeparator(-1);
        // MenuItemBits rather than awt::MenuItemStyle: the toolkit has no word for
        // a row that is only there to be read, vcl does.
        xMenu->insertItem(4, u"(no open tabs)"_ustr,
                          static_cast<sal_Int16>(MenuItemBits::NOSELECT), -1);
    }
    else
    {
        xMenu->insertSeparator(-1);
        for (size_t i = 0; i < std::min(m_aTabs.size(), MaxTabsInMenu); ++i)
        {
            const scribe::TabEntry& rTab = m_aTabs[i];
            // The tab's own word for itself, with the strip's mark for a document
            // that holds something not written down.
            OUString aName = rTab.aLabel;
            if (aName.isEmpty())
                aName = INetURLObject(rTab.aUrl)
                            .GetLastName(INetURLObject::DecodeMechanism::WithCharset);
            if (rTab.bModified)
                aName += "*";
            // "1 name", the number as the key that picks it
            const sal_Int16 nId = static_cast<sal_Int16>(FirstTabId + i);
            xMenu->insertItem(nId, u"~" + OUString::number(i + 1) + " " + aName,
                              static_cast<sal_Int16>(awt::MenuItemStyle::RADIOCHECK), -1);
            xMenu->checkItem(nId, rTab.aUrl == aCurrent);
            // the whole path as the tip: names alone do not tell two files apart
            OUString aPath = INetURLObject(rTab.aUrl).getFSysPath(FSysStyle::Detect);
            xMenu->setTipHelpText(nId, aPath.isEmpty() ? rTab.aUrl : aPath);
        }
    }

    xMenu->insertSeparator(-1);
    xMenu->insertItem(ID_WINDOWS, u"~Windows..."_ustr, 0, -1);
    xMenu->setCommand(ID_WINDOWS, CMD_WINDOWS);
    xMenu->enableItem(ID_WINDOWS, bTabs);
}

void WindowMenuController::itemSelected(const awt::MenuEvent& rEvent)
{
    rtl::Reference<VCLXPopupMenu> xMenu;
    uno::Reference<frame::XFrame> xFrame;
    std::vector<scribe::TabEntry> aTabs;
    {
        std::unique_lock aLock(m_aMutex);
        xMenu = m_xPopupMenu;
        xFrame = m_xFrame;
        aTabs = m_aTabs;
    }
    if (!xMenu.is())
        return;

    try
    {
        const OUString aCommand = xMenu->getCommand(rEvent.MenuId);
        if (!aCommand.isEmpty())
        {
            // Through the frame this menu belongs to: without one the command goes
            // to the desktop's active frame, which Scribe's hand-made frame is not.
            if (!comphelper::dispatchCommand(aCommand, xFrame, {}))
                SAL_WARN("scribe", "window menu: nobody takes " << aCommand);
            return;
        }

        if (rEvent.MenuId < FirstTabId)
            return;
        const size_t nIndex = static_cast<size_t>(rEvent.MenuId - FirstTabId);
        if (nIndex >= aTabs.size())
            return;
        // The panel's own ShowTab: the tab is its page to bring forward, and it
        // tells the shell and the bar about it the way a click on the tab does.
        if (const scribe::TabAccess* pAccess = scribe::GetTabAccess())
            if (pAccess->mpShow)
                pAccess->mpShow(pAccess->mpPanel, aTabs[nIndex].aUrl);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "window menu: " << rException.Message);
    }
}
}

extern "C" SAL_DLLPUBLIC_EXPORT uno::XInterface*
com_sun_star_comp_scribe_WindowMenuController_get_implementation(
    uno::XComponentContext* pContext, uno::Sequence<uno::Any> const&)
{
    return cppu::acquire(new WindowMenuController(pContext));
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
