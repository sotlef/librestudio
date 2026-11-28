/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

// Syntax and Encoding: the two sub-menus whose items are the language table and
// the encoding table, so that they are built each time they open instead of
// every language and every encoding being written out as a command in four
// places.
//
// Why a controller and not a command per item: the StateMethod of a slot is
// asked with nothing but that slot's own id in the item set
// (SfxShell::GetSlotState, sfx2/source/control/shell.cxx), so one command shared
// by thirty items can never tell which of them is asking, and therefore can
// never mark the one that is on.  A controller marks them itself, with the same
// three lines for whatever the table holds.
//
// Modelled on framework's ToolbarModeMenuController, which is the office's own
// radio list inside a controller menu, and on
// code/source/recentprojectsmenucontroller.cxx, which is this tree's.

#include "appstate.hxx"
#include "languages.hxx"

// The encoding table lives with the code that reads files, so that a document and
// the menu above it cannot have two lists to keep in step.
#include "encoding.hxx"

#include <com/sun/star/awt/MenuItemStyle.hpp>
#include <com/sun/star/awt/MenuEvent.hpp>
#include <com/sun/star/awt/XPopupMenu.hpp>
#include <com/sun/star/code/document/XTextDocument.hpp>
#include <com/sun/star/code/document/theDocumentManager.hpp>
#include <com/sun/star/frame/FeatureStateEvent.hpp>
#include <comphelper/processfactory.hxx>
#include <cppuhelper/supportsservice.hxx>
#include <sal/log.hxx>
#include <svtools/popupmenucontrollerbase.hxx>
#include <toolkit/awt/vclxmenu.hxx>
#include <vcl/svapp.hxx>

#include <vector>

using namespace css;

namespace
{
constexpr OUString CMD_REOPEN_ENCODING = u".uno:ScribeReopenEncoding"_ustr;
constexpr OUString PLAIN_TEXT = u"Plain Text"_ustr;

/// The document of the tab the menu was opened over; null when there is none,
/// which an empty Scribe still allows -- the menu bar is there before the first
/// tab is.
///
/// Asked of the document manager rather than of Scribe's window: this library is
/// loaded by name through the service manager and cannot reach the panel, and the
/// document is where a language and an encoding actually live -- which is why
/// both are attributes of XTextDocument rather than business of this menu.
uno::Reference<code::document::XTextDocument> CurrentDocument()
{
    const OUString aUrl = scribe::CurrentTabUrl();
    if (aUrl.isEmpty())
        return {};
    try
    {
        const auto xDocument
            = code::document::theDocumentManager::get(comphelper::getProcessComponentContext())
                  ->getDocument(aUrl);
        return uno::Reference<code::document::XTextDocument>(xDocument, uno::UNO_QUERY);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "the menu cannot ask for the document: " << rException.Message);
        return {};
    }
}

/// What the two controllers below have in common: being a popup-menu controller.
class ScribeSubmenuController : public svt::PopupMenuControllerBase
{
protected:
    using svt::PopupMenuControllerBase::disposing;

    explicit ScribeSubmenuController(const uno::Reference<uno::XComponentContext>& xContext)
        : svt::PopupMenuControllerBase(xContext)
    {
    }

    // XServiceInfo
    sal_Bool SAL_CALL supportsService(const OUString& rName) override
    {
        return cppu::supportsService(this, rName);
    }
    uno::Sequence<OUString> SAL_CALL getSupportedServiceNames() override
    {
        return { u"com.sun.star.frame.PopupMenuController"_ustr };
    }

    // XStatusListener.  These menus follow the document rather than a command
    // state, and they are rebuilt when they open -- which is the only moment
    // their contents could have gone wrong.
    void SAL_CALL statusChanged(const frame::FeatureStateEvent&) override {}

    // XMenuListener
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

    virtual void fill(const uno::Reference<awt::XPopupMenu>& xMenu) = 0;
};

/// Syntax: every language the table colours, with the one the text is being read
/// as marked, and "Auto Detect" to give the choice back to the file's name.
class LanguageMenuController final : public ScribeSubmenuController
{
public:
    explicit LanguageMenuController(const uno::Reference<uno::XComponentContext>& xContext)
        : ScribeSubmenuController(xContext)
    {
    }

    OUString SAL_CALL getImplementationName() override
    {
        return u"com.sun.star.comp.scribe.LanguageMenuController"_ustr;
    }

    void SAL_CALL itemSelected(const awt::MenuEvent& rEvent) override;

private:
    void fill(const uno::Reference<awt::XPopupMenu>& xMenu) override;

    /// One entry per item, in id order (an item's id is its index plus one); empty
    /// for "Auto Detect", which is the choice of nothing.  A separator takes no id
    /// and no entry, which is why the two cannot simply be one list.
    std::vector<OUString> m_aMimeTypes;
};

void LanguageMenuController::fill(const uno::Reference<awt::XPopupMenu>& xMenu)
{
    SolarMutexGuard aGuard;
    resetPopupMenu(xMenu);
    m_aMimeTypes.clear();

    OUString aForced;
    OUString aEffective;
    const auto xDocument = CurrentDocument();
    if (xDocument.is())
    {
        aForced = xDocument->getForcedMimeType();
        aEffective = xDocument->getMimeType(); // the chosen one, when there is one
    }

    // Which item to mark: what the user chose, or what the name gave while nobody
    // chose, and nothing of ours when neither knows -- which marks "Auto Detect".
    // Exactly one item is marked: a menu with a mark on both the choice and the
    // answer that happens to agree with it reads as a bug.
    OUString aMarked;
    if (!aForced.isEmpty())
        aMarked = aForced;
    else if (scribe::LanguageNameOf(OUString(), aEffective) != PLAIN_TEXT)
        aMarked = aEffective;

    xMenu->insertItem(1, u"Auto Detect (from the file name)"_ustr,
                      static_cast<sal_Int16>(awt::MenuItemStyle::RADIOCHECK), -1);
    m_aMimeTypes.push_back(OUString());
    xMenu->insertSeparator(-1);

    sal_Int16 nId = 2;
    for (const scribe::LanguageInfo& rInfo : scribe::KnownLanguages())
    {
        xMenu->insertItem(nId, rInfo.aName, static_cast<sal_Int16>(awt::MenuItemStyle::RADIOCHECK),
                          -1);
        m_aMimeTypes.push_back(rInfo.aMimeType);
        ++nId;
    }

    for (size_t i = 0; i < m_aMimeTypes.size(); ++i)
        xMenu->checkItem(static_cast<sal_Int16>(i + 1), m_aMimeTypes[i] == aMarked);
}

void LanguageMenuController::itemSelected(const awt::MenuEvent& rEvent)
{
    std::vector<OUString> aMimeTypes;
    {
        std::unique_lock aLock(m_aMutex);
        aMimeTypes = m_aMimeTypes;
    }
    if (rEvent.MenuId < 1)
        return;
    const size_t nIndex = static_cast<size_t>(rEvent.MenuId) - 1;
    if (nIndex >= aMimeTypes.size())
        return;

    const auto xDocument = CurrentDocument();
    if (!xDocument.is())
        return;
    try
    {
        // The document tells whoever listens -- the highlighting through the token
        // controller, the status bar and the session through the panel -- which is
        // why this does not have to notify anyone itself.
        xDocument->setForcedMimeType(aMimeTypes[nIndex]);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "cannot choose the language: " << rException.Message);
    }
}

/// Encoding: the table, grouped the way the families group (Unicode, Cyrillic,
/// ...), the encoding the file was read as marked.  Choosing one converts the open
/// document: the text stays and the next save writes it over.  Reading the same
/// bytes as another encoding is the item at the bottom, which needs a choice of
/// its own and so is a dialog -- a controller cannot put a sub-menu inside the
/// menu it fills.
class EncodingMenuController final : public ScribeSubmenuController
{
public:
    explicit EncodingMenuController(const uno::Reference<uno::XComponentContext>& xContext)
        : ScribeSubmenuController(xContext)
    {
    }

    OUString SAL_CALL getImplementationName() override
    {
        return u"com.sun.star.comp.scribe.EncodingMenuController"_ustr;
    }

    void SAL_CALL itemSelected(const awt::MenuEvent& rEvent) override;

private:
    void fill(const uno::Reference<awt::XPopupMenu>& xMenu) override;

    std::vector<OUString> m_aEncodings;
    /// The id of "Reopen with Encoding...", 0 while there was no document to
    /// reopen anything of.
    sal_Int16 m_nReopenId = 0;
};

void EncodingMenuController::fill(const uno::Reference<awt::XPopupMenu>& xMenu)
{
    SolarMutexGuard aGuard;
    resetPopupMenu(xMenu);
    m_aEncodings.clear();
    m_nReopenId = 0;

    const auto xDocument = CurrentDocument();
    const bool bHasDocument = xDocument.is();
    OUString aCurrent;
    if (bHasDocument)
    {
        try
        {
            aCurrent = xDocument->getEncoding();
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("scribe", "cannot ask the encoding: " << rException.Message);
        }
    }

    OUString aGroup;
    sal_Int16 nId = 1;
    for (const codeservices::TextEncodingInfo& rInfo : codeservices::TextEncodings())
    {
        if (!aGroup.isEmpty() && rInfo.aGroup != aGroup)
            xMenu->insertSeparator(-1);
        aGroup = rInfo.aGroup;
        xMenu->insertItem(nId, rInfo.aLabel, static_cast<sal_Int16>(awt::MenuItemStyle::RADIOCHECK),
                          -1);
        xMenu->checkItem(nId, rInfo.aName == aCurrent);
        xMenu->enableItem(nId, bHasDocument);
        m_aEncodings.push_back(rInfo.aName);
        ++nId;
    }

    if (m_aEncodings.empty())
        return;

    xMenu->insertSeparator(-1);
    m_nReopenId = nId;
    xMenu->insertItem(m_nReopenId, u"Reopen with Encoding..."_ustr, 0, -1);
    xMenu->setCommand(m_nReopenId, CMD_REOPEN_ENCODING);
    xMenu->enableItem(m_nReopenId, bHasDocument);
}

void EncodingMenuController::itemSelected(const awt::MenuEvent& rEvent)
{
    std::vector<OUString> aEncodings;
    sal_Int16 nReopenId = 0;
    {
        std::unique_lock aLock(m_aMutex);
        aEncodings = m_aEncodings;
        nReopenId = m_nReopenId;
    }

    if (rEvent.MenuId == nReopenId && nReopenId != 0)
    {
        // The shell's business: the dialog needs a window of its own and the tab
        // that is showing, neither of which is this controller's to know.
        dispatchCommand(CMD_REOPEN_ENCODING, {});
        return;
    }

    if (rEvent.MenuId < 1)
        return;
    const size_t nIndex = static_cast<size_t>(rEvent.MenuId) - 1;
    if (nIndex >= aEncodings.size())
        return;

    const auto xDocument = CurrentDocument();
    if (!xDocument.is())
        return;
    try
    {
        xDocument->setEncoding(aEncodings[nIndex]);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "cannot choose the encoding: " << rException.Message);
    }
}
}

extern "C" SAL_DLLPUBLIC_EXPORT uno::XInterface*
com_sun_star_comp_scribe_LanguageMenuController_get_implementation(
    uno::XComponentContext* pContext, uno::Sequence<uno::Any> const&)
{
    return cppu::acquire(new LanguageMenuController(pContext));
}

extern "C" SAL_DLLPUBLIC_EXPORT uno::XInterface*
com_sun_star_comp_scribe_EncodingMenuController_get_implementation(
    uno::XComponentContext* pContext, uno::Sequence<uno::Any> const&)
{
    return cppu::acquire(new EncodingMenuController(pContext));
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
