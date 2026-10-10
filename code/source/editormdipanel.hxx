/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "editor/codeeditview.hxx"
#include "editor/editorbars.hxx"
#include "workbench.hxx"

#include <com/sun/star/code/document/XDocumentListener.hpp>
#include <com/sun/star/code/document/XTextDocument.hpp>

#include <vcl/InterimItemWindow.hxx>

#include <map>
#include <memory>
#include <vector>

namespace code { class UiNotifier; class EditorBars; }
namespace weld { class Builder; }
namespace weld { class MDI; }
namespace weld { class Widget; }

// The editor area's MDI widget host: a real weld::MDI (include/vcl/weld/MDI.hxx,
// implemented for gtk3/Qt in vcl/unx/gtk3/gtkinst.cxx and vcl/qt5/QtInstanceMDI.cxx)
// replacing both the old svtools::TabBar-based tab strip and this session's
// own, rejected hand-composed EditorTabBar (weld::Button/weld::Box
// composition) -- weld::MDI owns the open-document model (close/dirty/
// pinned) and the per-document content area itself; this class is a thin
// consumer: open the starting demo documents, give each its content
// widget, and react to close requests.
class EditorMDIPanel final : public InterimItemWindow, public code::EditorSurface
{
public:
    explicit EditorMDIPanel(vcl::Window* pParent);
    virtual ~EditorMDIPanel() override;
    virtual void dispose() override;

    // code::EditorSurface
    virtual void ShowDocument(const OUString& rUrl,
                              const css::code::core::Position* pPosition) override;
    virtual void ShowRange(const OUString& rUrl, const css::code::core::Range& rRange,
                           bool bTakeFocus) override;
    virtual void ReplaceRange(const OUString& rUrl, const css::code::core::Range& rRange,
                              const OUString& rNewText) override;
    virtual bool SaveCurrentDocument() override;
    void ShowDocumentAt(const OUString& rUrl, const css::code::core::Position* pPosition,
                        const css::code::core::Range* pRange, bool bTakeFocus = false);
    virtual OUString CurrentDocumentUrl() override;
    virtual bool CurrentCaret(css::code::core::Position& rCaret) override;
    virtual bool DoEditCommand(::code::EditCommand eCommand) override;
    virtual std::vector<::code::EditorTab> OpenTabs() override;
    virtual void RestoreTab(const ::code::EditorTab& rTab) override;
    virtual bool CloseTab(const OUString& rUrl) override;

    /// Tools > Options changed: every open editor lays its text out anew.
    void SettingsChanged();

private:
    // weld::MDI itself only owns the tab strip and a bare native container
    // per document (the same relationship weld::Notebook::get_page() has
    // to its tab pages) -- the content widget, and the builder that
    // constructed it, are this class' own to keep alive.
    struct DocumentContent
    {
        std::unique_ptr<weld::Builder> mxBuilder;
        // the box around the strips and the view; looking it up attaches it
        // to the page, the widgets in it are looked up by the view and the bars
        std::unique_ptr<weld::Container> mxRoot;
        // looking up the .ui's root widget is what attaches it into the MDI page
        // (Builder::weld_X() parents whatever it looks up if that object is
        // still parentless); the view does that when it takes its scrolled window
        std::unique_ptr<::code::CodeEditView> mxView;
        // after the view: they let go of it first
        std::unique_ptr<::code::EditorBars> mxBars;
        OUString msUrl;
        // the name of the tab without the mark of a changed document
        OUString msName;
    };

    static css::uno::Reference<css::code::document::XTextDocument> DocumentOf(const OUString& rUrl);
    void SyncWithDocuments();

    DECL_LINK(CloseRequestHdl, int, void);
    /// the tab says that its document is changed, as the user chose (Tools > Options)
    void UpdateTabMark(int nDocId, const DocumentContent& rContent, bool bDirty);
    /// the tab's closing, with the question for a changed document; false if cancelled
    bool CloseDocumentTab(int nDocId);
    DECL_LINK(CurrentDocumentHdl, int, void);
    void UpdateOutlines();

    std::unique_ptr<weld::MDI> mxMDI;
    std::map<int, DocumentContent> maDocumentContents;
    std::shared_ptr<::code::UiNotifier> mxNotifier;
    css::uno::Reference<css::code::document::XDocumentListener> mxListener;
    // the symbols of the files: the lists above the editors follow them
    std::shared_ptr<::code::UiNotifier> mxIndexNotifier;
    css::uno::Reference<css::code::document::XDocumentListener> mxIndexListener;
};

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
