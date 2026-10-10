/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "editorbars.hxx"

#include <com/sun/star/code/index/XSymbolIndex.hpp>
#include <com/sun/star/code/index/theSymbolIndex.hpp>
#include <com/sun/star/code/project/ItemKind.hpp>
#include <com/sun/star/code/project/XProject.hpp>
#include <com/sun/star/code/project/XProjectItem.hpp>
#include <com/sun/star/code/project/XProjectManager.hpp>
#include <com/sun/star/code/project/XProjectTarget.hpp>
#include <com/sun/star/code/project/XProjectTargets.hpp>
#include <com/sun/star/code/project/theProjectManager.hpp>
#include <comphelper/processfactory.hxx>
#include <comphelper/scopeguard.hxx>
#include <vcl/svapp.hxx>
#include <sal/log.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Button.hxx>
#include <vcl/weld/ComboBox.hxx>
#include <vcl/weld/Label.hxx>
#include <vcl/weld/Menu.hxx>
#include <tools/gen.hxx>

#include <algorithm>

using namespace css;
using namespace css::code;

namespace code
{
namespace
{
constexpr int ZoomSteps[] = { 20, 50, 70, 100, 150, 200, 400 };

bool HoldsFile(const uno::Reference<project::XProjectItem>& xItem, const OUString& rUrl)
{
    if (xItem->getUrl() == rUrl && xItem->getKind() == project::ItemKind_FILE)
        return true;
    for (const auto& xChild : xItem->getChildren())
        if (xChild.is() && HoldsFile(xChild, rUrl))
            return true;
    return false;
}

/// The directory a project's URL stands for, with the closing "/".
OUString DirectoryOf(const uno::Reference<project::XProject>& xProject)
{
    OUString aRoot = xProject->getUrl();
    // a project that is a file lies in the directory of the file
    if (!aRoot.endsWith("/") && aRoot.lastIndexOf('.') > aRoot.lastIndexOf('/'))
        aRoot = aRoot.copy(0, aRoot.lastIndexOf('/'));
    return aRoot.endsWith("/") ? aRoot : aRoot + "/";
}
}

EditorBars::EditorBars(weld::Builder& rBuilder, weld::Widget& rOrigin, CodeEditView& rView,
                       uno::Reference<document::XTextDocument> xDocument)
    : m_rOrigin(rOrigin)
    , m_rView(rView)
    , m_xDocument(std::move(xDocument))
    , m_xProjects(rBuilder.weld_combo_box(u"projectbox"_ustr))
    , m_xScopes(rBuilder.weld_combo_box(u"scopebox"_ustr))
    , m_xFunctions(rBuilder.weld_combo_box(u"functionbox"_ustr))
    , m_xZoom(rBuilder.weld_combo_box(u"zoombox"_ustr))
    , m_xPosition(rBuilder.weld_label(u"positionlabel"_ustr))
    , m_xIndent(rBuilder.weld_button(u"indentbutton"_ustr))
    , m_xEol(rBuilder.weld_button(u"eolbutton"_ustr))
    , m_xIndentMenu(rBuilder.weld_menu(u"indentmenu"_ustr))
    , m_xEolMenu(rBuilder.weld_menu(u"eolmenu"_ustr))
{
    m_xProjects->connect_changed(LINK(this, EditorBars, ProjectHdl));
    m_xScopes->connect_changed(LINK(this, EditorBars, ScopeHdl));
    m_xFunctions->connect_changed(LINK(this, EditorBars, FunctionHdl));

    for (int nPercent : ZoomSteps)
        m_xZoom->append_text(OUString::number(nPercent) + "%");
    m_xZoom->set_entry_width_chars(5);
    m_xZoom->connect_changed(LINK(this, EditorBars, ZoomPickHdl));
    m_xZoom->connect_entry_activate(LINK(this, EditorBars, ZoomEnterHdl));
    ShowZoom(m_rView.GetZoom());

    m_xEol->connect_clicked(LINK(this, EditorBars, EolHdl));
    m_xIndent->connect_clicked(LINK(this, EditorBars, IndentHdl));

    // the view tells when the caret or the file's make-up changed, and when
    // the wheel zoomed it
    m_rView.SetStatusHandler([this] { StatusChanged(); });
    m_rView.SetZoomHandler([this](int nPercent) { ShowZoom(nPercent); });
    StatusChanged();
    Update();
}

EditorBars::~EditorBars()
{
    m_rView.SetStatusHandler({});
    m_rView.SetZoomHandler({});
}

OUString EditorBars::EolText(CodeEditView::LineEnding eEnding)
{
    switch (eEnding)
    {
        case CodeEditView::LineEnding::CRLF:
            return u"CRLF"_ustr;
        case CodeEditView::LineEnding::CR:
            return u"CR"_ustr;
        case CodeEditView::LineEnding::Mixed:
            return u"MIXED"_ustr;
        default:
            return u"LF"_ustr;
    }
}

OUString EditorBars::IndentText(CodeEditView::IndentStyle eStyle)
{
    switch (eStyle)
    {
        case CodeEditView::IndentStyle::Tabs:
            return u"Tabs"_ustr;
        case CodeEditView::IndentStyle::Mixed:
            return u"MIXED"_ustr;
        default:
            return u"Spaces"_ustr;
    }
}

void EditorBars::StatusChanged()
{
    const CodeEditView::Status aStatus = m_rView.GetStatus();
    OUString aPosition
        = "Ln: " + OUString::number(aStatus.nLine) + "  Ch: " + OUString::number(aStatus.nCharacter);
    // under an indent the column tells where the text is, which Ch does not
    if (aStatus.bIndented)
        aPosition += "  Col: " + OUString::number(aStatus.nColumn);
    m_xPosition->set_label(aPosition);
    m_xEol->set_label(EolText(aStatus.eLineEnding));
    m_xIndent->set_label(IndentText(aStatus.eIndent));
    FollowCaret();
}

// ---- zoom -----------------------------------------------------------------

void EditorBars::ShowZoom(int nPercent)
{
    m_bUpdating = true;
    m_xZoom->set_entry_text(OUString::number(nPercent) + "%");
    m_bUpdating = false;
}

void EditorBars::ApplyZoomText()
{
    // "150", "150%" and " 150 % " are all 150 percent
    OUString aText = m_xZoom->get_active_text().replaceAll("%", "").trim();
    const sal_Int32 nPercent = aText.toInt32();
    if (nPercent > 0)
        m_rView.SetZoom(nPercent);
    // what was typed may have been clamped, or not a number at all
    ShowZoom(m_rView.GetZoom());
}

IMPL_LINK_NOARG(EditorBars, ZoomPickHdl, weld::ComboBox&, void)
{
    // A key typed into the box changes it too; only a pick from the list is
    // meant, which is when the text is exactly that of an entry.  (Not
    // changed_by_direct_pick(): the Qt box does not have it.)
    if (m_bUpdating)
        return;
    const int nActive = m_xZoom->get_active();
    if (nActive >= 0 && m_xZoom->get_text(nActive) == m_xZoom->get_active_text())
        ApplyZoomText();
}

IMPL_LINK_NOARG(EditorBars, ZoomEnterHdl, weld::ComboBox&, bool)
{
    ApplyZoomText();
    m_rView.TakeFocus();
    return true;
}

// ---- line ends and indentation ---------------------------------------------

tools::Rectangle EditorBars::ButtonArea(weld::Button& rButton) const
{
    // The toolkits read the rectangle of popup_at_rect differently: Qt takes it
    // relative to the parent widget (the button) and maps it to the screen
    // itself; gtk3 takes it in the coordinates of the window the button is
    // drawn in, which here is the editor's, not the button's.
    if (!Application::GetToolkitName().startsWith("gtk"))
        return tools::Rectangle(Point(0, 0), rButton.get_preferred_size());
    int nX = 0, nY = 0, nWidth = 0, nHeight = 0;
    if (!rButton.get_extents_relative_to(m_rOrigin, nX, nY, nWidth, nHeight))
        return tools::Rectangle(Point(0, 0), rButton.get_preferred_size());
    return tools::Rectangle(Point(nX, nY), Size(nWidth, nHeight));
}

IMPL_LINK(EditorBars, EolHdl, weld::Button&, rButton, void)
{
    // The menu runs its own loop: a click on a button while one is up must not
    // open a second inside it, or the window cannot be closed.
    if (m_bMenuUp)
        return;
    m_bMenuUp = true;
    comphelper::ScopeGuard aDone([this] { m_bMenuUp = false; });
    // the one the file has is marked
    const CodeEditView::LineEnding eNow = m_rView.GetStatus().eLineEnding;
    m_xEolMenu->set_active(u"eolcrlf"_ustr, eNow == CodeEditView::LineEnding::CRLF);
    m_xEolMenu->set_active(u"eollf"_ustr, eNow == CodeEditView::LineEnding::LF);
    m_xEolMenu->set_active(u"eolcr"_ustr, eNow == CodeEditView::LineEnding::CR);
    const OUString aPicked
        = m_xEolMenu->popup_at_rect(&rButton, ButtonArea(rButton), weld::Placement::Under);
    if (aPicked == "eolcrlf")
        m_rView.ConvertLineEndings(CodeEditView::LineEnding::CRLF);
    else if (aPicked == "eollf")
        m_rView.ConvertLineEndings(CodeEditView::LineEnding::LF);
    else if (aPicked == "eolcr")
        m_rView.ConvertLineEndings(CodeEditView::LineEnding::CR);
    m_rView.TakeFocus();
}

IMPL_LINK(EditorBars, IndentHdl, weld::Button&, rButton, void)
{
    if (m_bMenuUp)
        return;
    m_bMenuUp = true;
    comphelper::ScopeGuard aDone([this] { m_bMenuUp = false; });
    const CodeEditView::IndentStyle eNow = m_rView.GetStatus().eIndent;
    m_xIndentMenu->set_active(u"indentspaces"_ustr, eNow == CodeEditView::IndentStyle::Spaces);
    m_xIndentMenu->set_active(u"indenttabs"_ustr, eNow == CodeEditView::IndentStyle::Tabs);
    const OUString aPicked
        = m_xIndentMenu->popup_at_rect(&rButton, ButtonArea(rButton), weld::Placement::Under);
    if (aPicked == "indentspaces")
        m_rView.ConvertIndentation(true);
    else if (aPicked == "indenttabs")
        m_rView.ConvertIndentation(false);
    m_rView.TakeFocus();
}

// ---- projects ---------------------------------------------------------------

void EditorBars::ReadProjects()
{
    std::vector<OUString> aNames;
    try
    {
        const OUString aUrl = m_xDocument->getUrl();
        const auto xManager = project::theProjectManager::get(comphelper::getProcessComponentContext());
        const auto aProjects = xManager->getOpenProjects();
        // the targets whose sources hold the file: what the other IDEs call projects
        for (const auto& xProject : aProjects)
        {
            uno::Reference<project::XProjectTargets> xTargets(xProject, uno::UNO_QUERY);
            if (!xTargets.is())
                continue;
            for (const auto& xTarget : xTargets->getTargets())
            {
                uno::Reference<project::XProjectItem> xItem(xTarget, uno::UNO_QUERY);
                if (xItem.is() && HoldsFile(xItem, aUrl))
                    aNames.push_back(aProjects.getLength() > 1
                                         ? xTarget->getName() + " (" + xProject->getName() + ")"
                                         : xTarget->getName());
            }
        }
        // a file no target lists (a header, a script) belongs to the project
        // whose directory it is in
        if (aNames.empty())
            for (const auto& xProject : aProjects)
                if (aUrl.startsWith(DirectoryOf(xProject)))
                    aNames.push_back(xProject->getName());
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "cannot list the projects of the file: " << rException.Message);
    }

    m_bUpdating = true;
    m_xProjects->clear();
    for (const OUString& rName : aNames)
        m_xProjects->append_text(rName);
    if (!aNames.empty())
        m_xProjects->set_active(0);
    m_xProjects->set_sensitive(!aNames.empty());
    m_bUpdating = false;
}

IMPL_LINK_NOARG(EditorBars, ProjectHdl, weld::ComboBox&, void)
{
    // Which project a file is read as is not a choice the services have yet
    // (the compile command comes from the project that lists the file); the
    // list says where the file belongs.
}

// ---- scopes and functions -----------------------------------------------------

void EditorBars::ReadOutline()
{
    m_xOutline.reset();
    try
    {
        const auto xIndex = index::theSymbolIndex::get(comphelper::getProcessComponentContext());
        const uno::Sequence<index::Symbol> aSymbols = xIndex->getDocumentSymbols(m_xDocument->getUrl());
        // the lines the symbols are about: the document's
        const OUString aText = m_xDocument->getText();
        std::vector<OUString> aLines;
        for (sal_Int32 nStart = 0;;)
        {
            const sal_Int32 nEol = aText.indexOf('\n', nStart);
            sal_Int32 nEnd = nEol < 0 ? aText.getLength() : nEol;
            if (nEnd > nStart && aText[nEnd - 1] == '\r')
                --nEnd;
            aLines.push_back(aText.copy(nStart, nEnd - nStart));
            if (nEol < 0)
                break;
            nStart = nEol + 1;
        }
        m_xOutline = std::make_unique<SymbolOutline>(aLines, aSymbols);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "cannot read the symbols of the file: " << rException.Message);
    }

    m_bUpdating = true;
    m_xScopes->clear();
    m_nShownScope = -1;
    if (m_xOutline && (!m_xOutline->Scopes().empty() || !m_xOutline->Functions().empty()))
    {
        m_xScopes->append_text(u"(Global Scope)"_ustr);
        for (const auto& rScope : m_xOutline->Scopes())
            m_xScopes->append_text(rScope.aSymbol.QualifiedName);
    }
    m_xScopes->set_sensitive(m_xScopes->get_count() > 0);
    m_bUpdating = false;
    FillFunctions(-1);
}

/// nScope: the index in the outline's scopes, -1 the global scope
void EditorBars::FillFunctions(int nScope)
{
    m_bUpdating = true;
    m_xFunctions->clear();
    m_aShownFunctions.clear();
    m_nShownScope = nScope;
    if (m_xOutline)
    {
        const OUString aScope = nScope < 0 ? OUString() : m_xOutline->Scopes()[nScope].aSymbol.QualifiedName;
        const auto& rFunctions = m_xOutline->Functions();
        for (size_t i = 0; i < rFunctions.size(); ++i)
        {
            const index::Symbol& rSymbol = rFunctions[i].aSymbol;
            if (rSymbol.Container != aScope)
                continue;
            m_aShownFunctions.push_back(static_cast<int>(i));
            m_xFunctions->append_text(rSymbol.Detail.isEmpty() ? rSymbol.Name : rSymbol.Detail);
        }
    }
    m_xFunctions->set_sensitive(m_xFunctions->get_count() > 0);
    m_bUpdating = false;
}

void EditorBars::FollowCaret()
{
    if (!m_xOutline || m_bUpdating || m_xScopes->get_count() == 0)
        return;
    const CodeEditView::Status aStatus = m_rView.GetStatus();
    const core::Position aCaret{ aStatus.nLine - 1, aStatus.nCharacter - 1 };
    const int nFunction = m_xOutline->FunctionAt(aCaret);
    int nScope = -1;
    if (nFunction >= 0)
    {
        // the scope that holds the function by name; the global one if none
        const OUString& rContainer = m_xOutline->Functions()[nFunction].aSymbol.Container;
        for (size_t i = 0; i < m_xOutline->Scopes().size(); ++i)
            if (m_xOutline->Scopes()[i].aSymbol.QualifiedName == rContainer)
                nScope = static_cast<int>(i);
    }
    else
        nScope = m_xOutline->ScopeAt(aCaret);

    m_bUpdating = true;
    m_xScopes->set_active(nScope + 1);
    m_bUpdating = false;
    if (nScope != m_nShownScope)
        FillFunctions(nScope);
    m_bUpdating = true;
    const auto it = std::find(m_aShownFunctions.begin(), m_aShownFunctions.end(), nFunction);
    if (it != m_aShownFunctions.end())
        m_xFunctions->set_active(static_cast<int>(it - m_aShownFunctions.begin()));
    else
        m_xFunctions->set_active(-1);
    m_bUpdating = false;
}

IMPL_LINK_NOARG(EditorBars, ScopeHdl, weld::ComboBox&, void)
{
    if (m_bUpdating || !m_xOutline)
        return;
    const int nScope = m_xScopes->get_active() - 1;
    FillFunctions(nScope);
    if (nScope >= 0)
    {
        m_rView.RevealPosition(m_xOutline->Scopes()[nScope].aSymbol.Range.Start);
        m_rView.TakeFocus();
    }
}

IMPL_LINK_NOARG(EditorBars, FunctionHdl, weld::ComboBox&, void)
{
    if (m_bUpdating || !m_xOutline)
        return;
    const int nRow = m_xFunctions->get_active();
    if (nRow < 0 || static_cast<size_t>(nRow) >= m_aShownFunctions.size())
        return;
    m_rView.RevealPosition(m_xOutline->Functions()[m_aShownFunctions[nRow]].aSymbol.Range.Start);
    m_rView.TakeFocus();
}

void EditorBars::Update()
{
    m_bOutdated = false;
    ReadProjects();
    ReadOutline();
    FollowCaret();
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
