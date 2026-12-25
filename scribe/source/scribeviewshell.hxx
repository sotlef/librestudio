/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <sfx2/viewfac.hxx>
#include <sfx2/viewsh.hxx>
#include <vcl/vclptr.hxx>

#include <ifaceids.hxx>

#include <memory>
#include <vector>

class SfxItemSet;
class SfxRequest;

namespace scribe
{
class EditorPanel;
class SessionKeeper;

/// Scribe's window: the tab strip and the editors under it (EditorPanel), the
/// session that keeps what is unsaved (SessionKeeper), and the answers to the
/// commands.
///
/// The menu, toolbar and status bar are not built here -- framework's
/// LayoutManager makes them from scribe/uiconfig/scribe/{menubar,toolbar,
/// statusbar}/*.xml.  What is here is the content window, which is registered
/// with SetWindow() so that the frame lays it out in the space the tool strips
/// leave (the reason is spelled out in code/source/codeviewshell.cxx's
/// InitPanels, which this follows).
class Shell final : public SfxViewShell
{
public:
    SFX_DECL_INTERFACE(SCRIBE_INTERFACE_VIEWSH)
    SFX_DECL_VIEWFACTORY(Shell);

    /// the view shell of the one window this application has; null before it is
    /// built and after it goes away
    static Shell* Current();

    EditorPanel& Panel() { return *mxPanel; }
    SessionKeeper& Session() { return *mxSession; }

    /// Opens one tab per file, showing the last (what a shell opened from a
    /// command line or a file manager wants).  Returns how many it could not
    /// open, so the caller can say so.
    sal_Int32 ShowFiles(const std::vector<OUString>& rUrls);

    virtual ~Shell() override;

    void Execute(SfxRequest& rReq);
    void GetState(SfxItemSet& rSet);

private:
    static void InitInterface_Impl();
    explicit Shell(SfxViewFrame& rFrame, SfxViewShell* pOldSh);

    void InitPanels();
    /// What the status bar's left item says: the last thing the user was told,
    /// "Ready" when there is nothing to tell.
    void SetStatusMessage(const OUString& rMessage);
    /// The tab strip, the caret or the text came into a different shape: ask
    /// the status items again and let the session write itself soon.
    void StateChanged();
    /// The title bar: the showing tab's name (with a '*' before it while it holds
    /// something not saved) and the application's name, or the application's name
    /// alone when no tab stands open.  Written only when it differs from what the
    /// window already says, since the state is asked again on every caret move.
    void UpdateWindowTitle();

    /// File > Open...: the picker, in the folder of the tab that is showing.
    std::vector<OUString> PickOpenFiles();
    /// File > Save As...: the picker with the tab's name in it; empty when the
    /// user backs out.  rTitle is what the picker says on its title bar, because
    /// File > Rename asks for a name in exactly this picker -- starting from the
    /// tab's own name in the tab's own folder -- and the user should be able to see
    /// which of the two commands is asking.
    OUString PickSaveAsName(const OUString& rTitle = u"Save As"_ustr);
    /// Encoding > Reopen with Encoding...: the encoding to read the file over as;
    /// empty when the user backs out.
    OUString PickReopenEncoding();
    /// The bar's encoding field, clicked: the menu a field like that shows -- the
    /// handful of encodings it lists, first what the text will be written in, then,
    /// below a line, what the same bytes will be read as.  Made here rather than by
    /// a controller of its own because the two things it asks of a tab (which
    /// encoding it has, which one to read it as) are the shell's to reach.
    void ShowEncodingMenu();
    /// The bar's language field, clicked: the languages Syntax lists, the mark on
    /// the one the text is being read as.  The two menus mark one state, so the
    /// rows and the mark come from the same table and the same answer.
    void ShowLanguageMenu();
    /// The bar's line-ending field, clicked: the three endings a file is written
    /// with, the mark on the one it uses.  Choosing one rewrites the text.
    void ShowLineEndingMenu();
    /// The bar's length field, clicked.  Nothing about a length can be chosen, so
    /// the menu holds the three things there is to ask of the file whose length is
    /// printed there: copy its name, copy its path, open the folder holding it.
    void ShowFileMenu();
    /// The window a field's menu hangs on, or null when there is no tab to ask
    /// anything of.  With nothing open a menu would have no row to mark and nothing
    /// to change, and an empty menu is the worse answer, since a popup hides what
    /// it greys out rather than showing it greyed.
    vcl::Window* FieldMenuParent() const;
    /// Remembers the folder of a file the user just opened or wrote, so that the
    /// next dialog starts where they last were instead of at the beginning.
    void NoteFolder(const OUString& rUrl);
    /// Run > Run...: the command line to run, with what has been run before in its
    /// list and the folder it will run in named on its face; empty when the user backs
    /// out.
    OUString PickRunCommand();
    /// The folder a Run command starts in, as a file URL: the one that holds the file
    /// of the tab that is showing, or empty -- which leaves the program where Scribe
    /// itself was started -- for a tab that has no file of its own yet.
    OUString RunWorkingDirectory() const;
    /// Starts one command and makes sure the user can see its printout: the pane is
    /// shown first, because a command that runs somewhere nothing is visible is
    /// indistinguishable from a command that did nothing.
    void StartRun(const OUString& rCommandLine);

    VclPtr<EditorPanel> mxPanel;
    std::unique_ptr<SessionKeeper> mxSession;
    OUString msMessage;
    /// The tab msMessage was said about.  The bar shows the sentence only while
    /// that tab is the one that stands: a new document, a switched-to tab or a
    /// closed one takes the language back, instead of leaving a word about a tab
    /// the user is no longer looking at (or one that is gone).
    OUString msMessageUrl;
    OUString msLastFolder;
    static Shell* spInstance;
};
}

// The .sdi compiler (svidl) cannot parse C++ namespaces.
typedef scribe::Shell scribe_Shell;

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
