/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "codeeditview.hxx"
#include "symboloutline.hxx"

#include <com/sun/star/code/document/XTextDocument.hpp>
#include <tools/gen.hxx>
#include <tools/link.hxx>

#include <memory>
#include <vector>

namespace weld
{
class Builder;
class Button;
class ComboBox;
class Label;
class Menu;
class Widget;
}

namespace code
{
/// The two strips around one editor, as the editors of the big IDEs have them.
/// Above: where the file belongs (the projects it may be part of), the scope
/// the caret is in and the function it is in, each a list to jump from.
/// Below: the zoom, the horizontal scroll bar (which the view drives), the
/// position of the caret, and the file's indentation and line ends, which can
/// be converted.
///
/// The widgets are in the same .ui as the view's (editordocumentcontent.ui);
/// this class is the controller of the strips, the view stays the editor.
class EditorBars
{
public:
    /// rOrigin is the widget whose top left corner is the origin of the
    /// native window the editor is in: a menu is placed in that window's
    /// coordinates.
    EditorBars(weld::Builder& rBuilder, weld::Widget& rOrigin, CodeEditView& rView,
               css::uno::Reference<css::code::document::XTextDocument> xDocument);
    ~EditorBars();

    /// The symbols or the projects may have changed: read them again.
    void Update();
    /// The symbols changed; read them when this editor is next shown.
    void MarkOutdated() { m_bOutdated = true; }
    bool IsOutdated() const { return m_bOutdated; }

private:
    DECL_LINK(ProjectHdl, weld::ComboBox&, void);
    DECL_LINK(ScopeHdl, weld::ComboBox&, void);
    DECL_LINK(FunctionHdl, weld::ComboBox&, void);
    DECL_LINK(ZoomPickHdl, weld::ComboBox&, void);
    DECL_LINK(ZoomEnterHdl, weld::ComboBox&, bool);
    DECL_LINK(EolHdl, weld::Button&, void);
    DECL_LINK(IndentHdl, weld::Button&, void);

    void StatusChanged();
    void ReadProjects();
    void ReadOutline();
    /// the lists follow the caret
    void FollowCaret();
    void FillFunctions(int nScope);
    void ApplyZoomText();
    void ShowZoom(int nPercent);
    static OUString EolText(CodeEditView::LineEnding eEnding);
    static OUString IndentText(CodeEditView::IndentStyle eStyle);

    // where the button is, for a menu to open under it
    tools::Rectangle ButtonArea(weld::Button& rButton) const;

    weld::Widget& m_rOrigin;
    CodeEditView& m_rView;
    css::uno::Reference<css::code::document::XTextDocument> m_xDocument;

    std::unique_ptr<weld::ComboBox> m_xProjects;
    std::unique_ptr<weld::ComboBox> m_xScopes;
    std::unique_ptr<weld::ComboBox> m_xFunctions;
    std::unique_ptr<weld::ComboBox> m_xZoom;
    std::unique_ptr<weld::Label> m_xPosition;
    std::unique_ptr<weld::Button> m_xIndent;
    std::unique_ptr<weld::Button> m_xEol;
    std::unique_ptr<weld::Menu> m_xIndentMenu;
    std::unique_ptr<weld::Menu> m_xEolMenu;

    std::unique_ptr<SymbolOutline> m_xOutline;
    /// the function list holds these functions of m_xOutline, in this order
    std::vector<int> m_aShownFunctions;
    /// the scope list: entry 0 is the global scope, entry n the scope n - 1
    int m_nShownScope = -1;
    bool m_bUpdating = false;
    // a button's menu is being shown
    bool m_bMenuUp = false;
    bool m_bOutdated = true;
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
