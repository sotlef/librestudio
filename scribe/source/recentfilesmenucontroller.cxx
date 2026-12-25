/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

// File > Recent Files: a sub-menu filled, each time it opens, with the files
// Scribe opened last (at most ten, newest first), the two commands that act on
// that history (reopen the last closed file, open all recent files) and a row
// that clears the list.  The recent list lives in store.cxx
// (<profile>/scribe/recent_files.json), shared with the shell through
// scribecore; the closed-file stack is in appstate.cxx, shared for the same
// reason.  This controller asks them and sends files to the shell, whose own
// Open command opens them.
//
// Modelled on code/source/recentprojectsmenucontroller.cxx, this tree's answer
// to the same menu for projects.

#include "appstate.hxx"
#include "store.hxx"

#include <com/sun/star/awt/MenuEvent.hpp>
#include <com/sun/star/awt/XPopupMenu.hpp>
#include <com/sun/star/beans/PropertyValue.hpp>
#include <com/sun/star/frame/FeatureStateEvent.hpp>
#include <com/sun/star/frame/XFrame.hpp>
#include <comphelper/dispatchcommand.hxx>
#include <comphelper/propertyvalue.hxx>
#include <cppuhelper/supportsservice.hxx>
#include <rtl/ref.hxx>
#include <sal/log.hxx>
#include <svtools/acceleratorexecute.hxx>
#include <svtools/popupmenucontrollerbase.hxx>
#include <tools/urlobj.hxx>
#include <toolkit/awt/vclxmenu.hxx>
#include <vcl/keycod.hxx>
#include <vcl/keycodes.hxx>
#include <vcl/menu.hxx>
#include <vcl/svapp.hxx>

#include <vector>

using namespace css;

namespace
{
constexpr OUString CMD_OPEN = u".uno:ScribeOpenFile"_ustr;
constexpr OUString CMD_OPEN_LAST_CLOSED = u".uno:ScribeOpenLastClosed"_ustr;
/// The formal argument of ScribeOpenFile that carries the file
/// (scribe/sdi/scribe.sdi's ScribeArgFileUrl).
constexpr OUString ARG_FILE_URL = u"ScribeArgFileUrl"_ustr;
/// Only marks the clear row for itemSelected; it is never dispatched.
constexpr OUString CMD_CLEAR = u".uno:ScribeClearRecentFiles"_ustr;
/// The same for Open All Recent Files: the row runs in this controller, which
/// has the list of entries in hand; there is no slot of that name.
constexpr OUString CMD_OPEN_ALL = u".uno:ScribeOpenAllRecentFiles"_ustr;

// The rows below the entries sit at fixed ids past the ten entries (1..10), so
// a separator or an empty list cannot make them collide with an entry's id.
constexpr sal_uInt16 ID_LAST_CLOSED = 100;
constexpr sal_uInt16 ID_OPEN_ALL = 101;
constexpr sal_uInt16 ID_CLEAR = 102;

class RecentFilesMenuController final : public svt::PopupMenuControllerBase
{
    using svt::PopupMenuControllerBase::disposing;

public:
    explicit RecentFilesMenuController(const uno::Reference<uno::XComponentContext>& xContext)
        : svt::PopupMenuControllerBase(xContext)
    {
    }

    // XServiceInfo
    OUString SAL_CALL getImplementationName() override
    {
        return u"com.sun.star.comp.scribe.RecentFilesMenuController"_ustr;
    }
    sal_Bool SAL_CALL supportsService(const OUString& rName) override
    {
        return cppu::supportsService(this, rName);
    }
    uno::Sequence<OUString> SAL_CALL getSupportedServiceNames() override
    {
        return { u"com.sun.star.frame.PopupMenuController"_ustr };
    }

    // XStatusListener.  The list follows the files the user opened, not a
    // command state, and it is rebuilt every time the menu opens.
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

    /// what the entries stand for, in menu order (an item's id is its index + 1)
    std::vector<OUString> m_aFiles;
};

void RecentFilesMenuController::fill(const uno::Reference<awt::XPopupMenu>& xMenu)
{
    SolarMutexGuard aGuard;
    resetPopupMenu(xMenu);

    m_aFiles.clear();
    scribe::LoadRecentFiles(m_aFiles);
    const bool bHasClosed = scribe::HasClosedFiles();

    if (m_aFiles.empty())
    {
        // Not disabled: a disabled row would show the framework's own text
        // instead, and the menu itself has to stay choosable for the framework
        // not to switch it off for good (the reason is spelled out in
        // windowmenucontroller.cxx).
        xMenu->insertItem(1, u"(no recent files)"_ustr,
                          static_cast<sal_Int16>(MenuItemBits::NOSELECT), -1);
        if (!bHasClosed)
            return;
    }
    else
    {
        for (size_t i = 0; i < m_aFiles.size(); ++i)
        {
            const INetURLObject aUrl(m_aFiles[i]);
            const OUString aName = aUrl.GetLastName(INetURLObject::DecodeMechanism::WithCharset);
            INetURLObject aDirectory(aUrl);
            aDirectory.removeSegment();
            OUString aDirectoryPath = aDirectory.getFSysPath(FSysStyle::Detect);
            if (aDirectoryPath.isEmpty()) // not a file URL
                aDirectoryPath
                    = aDirectory.GetMainURL(INetURLObject::DecodeMechanism::Unambiguous);
            OUString aLabel;
            if (i < 9)
                aLabel = "~" + OUString::number(i + 1) + ". " + aName + " (" + aDirectoryPath
                         + ")";
            else
                aLabel = "1~0. " + aName + " (" + aDirectoryPath + ")";

            const sal_uInt16 nId = static_cast<sal_uInt16>(i + 1);
            xMenu->insertItem(nId, aLabel, 0, -1);
            // the whole path as the tip: names alone do not tell two files apart
            OUString aTip = aUrl.getFSysPath(FSysStyle::Detect);
            xMenu->setTipHelpText(nId, aTip.isEmpty() ? m_aFiles[i] : aTip);
        }
    }

    xMenu->insertSeparator(-1);

    xMenu->insertItem(ID_LAST_CLOSED, u"Open ~Last Closed File"_ustr, 0, -1);
    xMenu->setCommand(ID_LAST_CLOSED, CMD_OPEN_LAST_CLOSED);
    xMenu->enableItem(ID_LAST_CLOSED, bHasClosed);
    // Shown at the right of the row as the global shortcut is spelled; the key
    // itself works through the Accelerators.xcu Scribe block, and the same
    // command is what that key dispatches.
    xMenu->setAcceleratorKeyEvent(
        ID_LAST_CLOSED,
        svt::AcceleratorExecute::st_VCLKey2AWTKey(
            vcl::KeyCode(KEY_T, /*bShift=*/true, /*bMod1=*/true, false, false)));

    xMenu->insertItem(ID_OPEN_ALL, u"Open ~All Recent Files"_ustr, 0, -1);
    xMenu->setCommand(ID_OPEN_ALL, CMD_OPEN_ALL);
    xMenu->enableItem(ID_OPEN_ALL, !m_aFiles.empty());

    xMenu->insertSeparator(-1);
    xMenu->insertItem(ID_CLEAR, u"~Clear List"_ustr, 0, -1);
    xMenu->setCommand(ID_CLEAR, CMD_CLEAR);
    xMenu->enableItem(ID_CLEAR, !m_aFiles.empty() || bHasClosed);
}

void RecentFilesMenuController::itemSelected(const awt::MenuEvent& rEvent)
{
    rtl::Reference<VCLXPopupMenu> xMenu;
    uno::Reference<frame::XFrame> xFrame;
    std::vector<OUString> aFiles;
    {
        std::unique_lock aLock(m_aMutex);
        xMenu = m_xPopupMenu;
        xFrame = m_xFrame;
        aFiles = m_aFiles;
    }
    if (!xMenu.is())
        return;

    try
    {
        const OUString aCommand = xMenu->getCommand(rEvent.MenuId);
        if (aCommand == CMD_CLEAR)
        {
            // The closed-file stack is history of the same files: after Clear
            // List Ctrl+Shift+T must not resurrect one of them.
            scribe::ClearRecentFiles();
            scribe::ClearClosedFiles();
            return;
        }
        if (aCommand == CMD_OPEN_LAST_CLOSED)
        {
            // The shell's own command: the same one Ctrl+Shift+T dispatches.
            if (!comphelper::dispatchCommand(aCommand, xFrame, {}))
                SAL_WARN("scribe", "recent files: nobody takes " << aCommand);
            return;
        }
        if (aCommand == CMD_OPEN_ALL)
        {
            // Oldest first, so that opening each one (which moves it to the top
            // of the list) leaves the list in its order and the newest file --
            // opened last -- is the tab the user ends up looking at.
            for (auto it = aFiles.rbegin(); it != aFiles.rend(); ++it)
            {
                uno::Sequence<beans::PropertyValue> aArgs{
                    comphelper::makePropertyValue(ARG_FILE_URL, *it)
                };
                if (!comphelper::dispatchCommand(CMD_OPEN, xFrame, aArgs))
                    SAL_WARN("scribe", "recent files: nobody takes " << CMD_OPEN);
            }
            return;
        }

        if (rEvent.MenuId < 1)
            return;
        const size_t nIndex = static_cast<size_t>(rEvent.MenuId) - 1;
        if (nIndex >= aFiles.size())
            return;
        const OUString aUrl = aFiles[nIndex];

        // Through the frame this menu belongs to: the shell's own Open command
        // takes the file as ScribeArgFileUrl (its SDI argument) instead of a
        // picker, and the shell notes the file again as opened and drops it
        // when it cannot be opened.
        uno::Sequence<beans::PropertyValue> aArgs{
            comphelper::makePropertyValue(ARG_FILE_URL, aUrl)
        };
        if (!comphelper::dispatchCommand(CMD_OPEN, xFrame, aArgs))
            SAL_WARN("scribe", "recent files: nobody takes " << CMD_OPEN);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "recent files: " << rException.Message);
    }
}
}

extern "C" SAL_DLLPUBLIC_EXPORT uno::XInterface*
com_sun_star_comp_scribe_RecentFilesMenuController_get_implementation(
    uno::XComponentContext* pContext, uno::Sequence<uno::Any> const&)
{
    return cppu::acquire(new RecentFilesMenuController(pContext));
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
