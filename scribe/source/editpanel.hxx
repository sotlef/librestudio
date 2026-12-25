/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "appstate.hxx"
#include "store.hxx"

#include <com/sun/star/code/document/XTextDocument.hpp>
#include <rtl/ref.hxx>
#include <vcl/InterimItemWindow.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/MDI.hxx>

#include <functional>
#include <map>
#include <memory>

namespace code
{
class CodeEditView;
class ServiceListener;
class UiNotifier;
}

namespace scribe
{
/// What the Edit menu and the toolbar ask of the tab that is showing.  Named
/// for what the editor does, not for the .uno: commands -- the panel knows
/// nothing about slots and their ids (code::Workbench::DoEditCommand is the
/// equivalent step on the other side, code/source/workbench.hxx).
enum class EditCommand
{
    Undo,
    Redo,
    Cut,
    Copy,
    Paste,
    SelectAll
};

/// What Edit > Folding asks of the tab that is showing, named for the editor's
/// own work rather than for the .uno: commands.
enum class FoldCommand
{
    Fold,
    Unfold,
    FoldAll,
    UnfoldAll
};

/// What the Tools menu asks of the tab that is showing, named the same way --
/// for the editor's work rather than for the .uno: commands.  The three case
/// entries are three because the menu has three items with three labels, and the
/// editor's own CaseKind has the same three answers; the panel is where the one
/// turns into the other.
enum class ToolCommand
{
    GoToLine,
    DuplicateLine,
    DeleteLine,
    SelectWord,
    UpperCase,
    LowerCase,
    InvertCase,
    ToggleComment,
    MoveLineUp,
    MoveLineDown,
    IndentBlock,
    OutdentBlock,
    TabsToSpaces,
    SpacesToTabs,
    ZoomIn,
    ZoomOut,
    ZoomReset,
    ToggleObserveMode
};

/// What Edit > Find/Replace asks of the tab that is showing.  The editor's
/// own search types are mapped at the boundary the way ToolCommand's are, so
/// that this header does not have to know the editor's header.
enum class FindMode
{
    Normal,
    Extended,
    Regex
};

struct FindOptions
{
    bool bMatchCase = false;
    bool bWholeWord = false;
    FindMode eMode = FindMode::Normal;
    bool bBackward = false;
    bool bWrapAround = true;
};

enum class FindStatus
{
    Found,
    NotFound,
    Empty,
    InvalidPattern,
    InvalidReplacement,
    ReadOnly
};

struct FindOutcome
{
    FindStatus eStatus = FindStatus::NotFound;
    sal_Int32 nReplaced = 0;
};

/// The endings a file can be written with, in this window's words.  The editor's
/// own enum is mapped at the boundary the way ToolCommand's entries are, so that
/// this header does not have to know the editor's header.  Mixed is the answer of
/// a file that uses more than one ending, which is nothing to convert to and
/// nothing to mark; None is a tab that is not there.
enum class LineEndingKind
{
    None,
    LF,
    CRLF,
    CR,
    Mixed
};

/// The strip of tabs and the editor under them: Scribe's whole window content,
/// where "Code" has an editor area plus a sidebar and a bottom dock.
///
/// The documents are the document manager's, never this window's -- a tab is a
/// view of a document the manager has open, and it appears, gets its dirty mark
/// and goes away as the manager's list and the documents' own state say. The
/// manager notifies on whatever thread the change happened on, so its listener
/// only pokes a code::UiNotifier, which does the tab work on the main thread
/// (code/source/uibridge.hxx).
///
/// What this class does not know is the session: it neither reads nor writes
/// scribe/session.json nor the snapshots in backup/. It says which tabs there
/// are and where the user stands in them, and takes them back when asked -- the
/// session's own business is in session.hxx.
class EditorPanel final : public InterimItemWindow
{
public:
    explicit EditorPanel(vcl::Window* pParent);
    virtual ~EditorPanel() override;

    /// Shows the document in a tab, opening it through the document manager if
    /// it is not open yet.  False when it cannot be read.
    bool ShowDocument(const OUString& rUrl);

    /// A tab on a document with no file of its own ("New 1").  False when there
    /// is nowhere in the profile to keep such a document's text, which is the
    /// only honest reason to refuse one -- the tab the user did not get is
    /// better than the notes that go nowhere.
    bool NewUntitled();

    /// Closes a tab as the user closes it: a document with unsaved changes is
    /// asked about first.  False when the user cancelled, so that whoever asked
    /// (Window > Close, the tab's own button) leaves things as they were.
    bool CloseCurrentTab();
    bool CloseTab(const OUString& rUrl);
    /// Closes every tab and asks nothing.  Leaving the application is not a
    /// question Scribe asks -- that is what the snapshots are for -- and the
    /// session restore uses this to put a half-restored set of tabs away.
    void CloseAllTabs();
    /// File > Close All But Active: every other tab, each one asked about if it
    /// holds something not written down.  Stops where the user says Cancel and
    /// returns how many tabs are left, because a command that closed four of seven
    /// and then met a refusal has to be able to say so.
    sal_Int32 CloseAllButCurrent();
    /// File > Close All Saved: every tab that can go without a question, the one
    /// showing included -- what is left is then exactly what the user has not been
    /// asked about.  Returns how many went.
    sal_Int32 CloseAllSaved();
    /// How many tabs Close All Saved could close without asking.  A row that would
    /// close nothing is greyed rather than clicked into nothing (Shell::GetState).
    sal_Int32 SavedTabCount() const;

    /// File > Save.  An untitled tab has no file to save to, so it becomes
    /// File > Save As and the caller gets false when the user backs out.
    bool SaveCurrentDocument();
    /// Writes the tab's text to rUrl -- in the encoding its document says it has,
    /// so that naming a file cannot rewrite it -- and moves the tab onto that file,
    /// in the same place in the strip, with the caret where it was and the encoding
    /// and language it had.  False when the file cannot be written -- then the tab,
    /// and its text, are left alone.
    bool SaveCurrentDocumentAs(const OUString& rUrl);
    /// Saves every document that has a file.  The untitled ones are left, each
    /// needing the user to name it: returns how many were written, or -1 when
    /// one of them failed.
    sal_Int32 SaveAllDocuments();
    /// Writes one tab's document to its own file, named rather than the tab that
    /// is showing: what the Windows dialog's Save does to the rows the user
    /// chose.  An untitled tab is asked for a name first, as File > Save asks it.
    bool SaveDocument(const OUString& rUrl);
    /// File > Rename...: gives the tab's file rNewUrl and moves the tab onto it, in
    /// the same place in the strip, with the caret, the zoom, the encoding and the
    /// language it had.  Nothing is written: the file goes on holding the bytes it
    /// held, so a tab with something not written down still has it and still says so
    /// -- which is the whole difference from SaveCurrentDocumentAs, and the reason
    /// this is not SaveAs called with the new name.  False, with the reason said,
    /// when the name is taken, the move fails, or the tab is untitled and so has no
    /// file of the user's to rename (File > Save As is the command that names one).
    bool RenameCurrentDocument(const OUString& rNewUrl);
    /// File > Delete File...: takes the tab's file off the disk and closes the tab.
    /// One question covers both the file and whatever the tab has not written down,
    /// so nothing is asked afterwards.  False when the user backed out or the file
    /// would not go.
    bool DeleteCurrentDocument();
    /// Throws the tab's changes away and reads its file again.
    bool ReloadCurrentDocument();
    /// Reads the tab's file again as rEncoding, whatever its bytes look like:
    /// Encoding > Reopen with Encoding..., for a file whose encoding was read
    /// wrong.  What was typed since the file was opened is lost, which is what
    /// the dialog says before it lets you.  False when the file cannot be read.
    bool ReopenCurrentAs(const OUString& rEncoding);
    /// Gives the tab's text rEncoding to be written in: the Encoding menu and the
    /// click on the bar's encoding field, for a file that should go on disk in
    /// another encoding.  Nothing on the screen changes -- only what the next save
    /// writes -- which is what separates this from ReopenCurrentAs, and why an
    /// untitled tab takes it too (it has no bytes read yet, but it will be written
    /// in what it is given).
    bool ConvertCurrentTo(const OUString& rEncoding);

    /// Gives the tab's text rMimeType as the language it is read as: the click on
    /// the bar's language field, asked exactly as Syntax > <language> asks it.  An
    /// empty rMimeType gives the choice back to the file's name, which is what the
    /// first row of that menu does.
    bool SetCurrentLanguage(const OUString& rMimeType);
    /// Writes the tab's text with eTo as the ending of every line: the click on the
    /// bar's line-ending field.  The text on the screen is rewritten (which is what
    /// separates this from ConvertCurrentTo, where only the next save changes).
    bool ConvertCurrentLineEndings(LineEndingKind eTo);

    /// Window > Next Tab / Previous Tab; false with one tab or none.
    bool ShowAdjacentTab(bool bForward);
    /// Shows the tab of that document; false when no tab holds it.
    bool ShowTab(const OUString& rUrl);
    /// Puts the caret at a 1-based line and column in the tab that is showing and
    /// brings it into view -- where a `-n42 -c7` on a command line leaves the user
    /// (scribe/source/scribeapp.cxx).  False when there is no tab to stand in.
    bool ShowPosition(sal_Int32 nLine, sal_Int32 nColumn);

    /// the document of the tab that is showing; empty when there is no tab
    OUString CurrentUrl() const;
    /// What the window title says about the tab that is showing: its label, with
    /// a leading '*' while it holds something not saved; empty when there is no
    /// tab.  The mark is the one the tab strip and Window menu are given (IsDirty),
    /// not the dot the tab strip may be set to show: a title always uses the star.
    OUString CurrentTitleLabel() const;
    /// The encoding of the tab that is showing, as the document answers it; empty
    /// when there is no tab to ask.  Encoding > Reopen with Encoding... starts the
    /// list there, so that the encoding in use is the one you move away from.
    OUString CurrentEncoding() const;
    /// The language to mark in the Syntax list for the tab that is showing: what
    /// the user chose, or, while nobody chose, what the file's name gave; empty
    /// when neither knows, which leaves the mark on "Auto Detect".  The same answer
    /// Syntax > <language> gives, because the two menus mark one state.
    OUString CurrentLanguageChoice() const;
    /// Which ending the tab showing writes its lines with; Mixed for a file that
    /// uses more than one, None when there is no tab.  Both leave the click menu
    /// with no row to mark.
    LineEndingKind CurrentLineEnding() const;
    sal_Int32 TabCount() const;
    bool IsUntitled(const OUString& rUrl) const;
    /// the name a tab shows for that file (its last path segment, decoded)
    static OUString DisplayName(const OUString& rUrl);
    /// the icon a tab shows for that file: the desktop's own for its type,
    /// asked of the toolkit this window was built with (see m_xBuilder)
    OUString TabIconOf(const OUString& rUrl) const;

    /// The tabs in the order of the strip, each with where the user stands in
    /// it: the state a session is made of, less the snapshots, which are the
    /// session's own affair.
    std::vector<TabState> TabStates() const;
    /// The same tabs in the two words a menu asks them for: the name it prints
    /// for each, and whether that tab holds something not written down yet.  The
    /// Window menu is filled by a component of scribeui and reaches this through
    /// TabAccess below, so it is asked for the answer rather than for the strip.
    std::vector<TabEntry> MenuTabs() const;
    /// Opens the tab at the end of the strip without showing it, with the caret,
    /// the scroll and the zoom back where they were -- and with the encoding and
    /// the language of the tab that was saved, which the document would otherwise
    /// have guessed again for itself.
    bool RestoreTab(const TabState& rTab);
    void SetCurrentTab(const OUString& rUrl);

    /// What the status bar's fields say about the tab showing, in the order they
    /// stand in the bar and in the words a tabbed editor's bar has always used for
    /// them; each is empty when there is none.  Every one of them is the tab's own
    /// answer rather than a copy kept for the bar, so a menu, the highlighting and
    /// the bar cannot disagree about what a document is.  The fifth field asks
    /// CurrentEncoding().
    OUString LanguageText() const;
    OUString SizeText() const;
    OUString PositionText() const;
    OUString LineEndingText() const;
    /// Called, on the main thread, when the caret moved, the text changed or the
    /// tabs came into a different shape: the shell asks the dispatcher to ask
    /// the status items again, and the session writes itself soon after.
    void SetChangedHandler(std::function<void()> aHandler) { m_aChangedHdl = std::move(aHandler); }
    /// Called, on the main thread, with a sentence for the user -- a file that
    /// could not be written, a tab that was left unsaved.  The shell shows it in
    /// the status bar; the panel has none of its own.
    void SetMessageHandler(std::function<void(const OUString&)> aHandler)
    {
        m_aMessageHdl = std::move(aHandler);
    }
    /// Called when a document has to be named to be saved -- the shell answers
    /// with its Save As dialog, and an empty name means the user backed out.
    /// Without it an untitled tab simply cannot be saved, which is what happens
    /// before the shell installs it, not after.
    void SetAskForNameHandler(std::function<OUString()> aHandler)
    {
        m_aAskForNameHdl = std::move(aHandler);
    }

    /// Gives the keyboard to the editor of the tab that is showing, so that
    /// typing goes to the text and not to the tab strip.  (Not TakeFocus: this
    /// window is itself a vcl::Window, whose own TakeFocus means something
    /// else.)
    void FocusEditor();

    /// A weld widget to build a dialog against: weld has no dialog without one
    /// (vcl::Application::CreateBuilder wants a weld::Widget*), and this window
    /// is a vcl one.  The tab strip, which lives as long as the panel does.
    weld::Widget* DialogParent() { return mxMDI.get(); }

    /// Does what the Edit menu asks in the tab that is showing; false when
    /// there is no tab to do it in.
    bool DoEditCommand(EditCommand eCommand);

    /// Edit > Find / Replace, and the two commands that repeat the last search:
    /// all four work on the tab that is showing and need one.  FindNext selects
    /// and reveals the match; ReplaceSelection changes the selection only when
    /// it is itself a match; ReplaceAll changes every match as one undo step.
    FindOutcome FindNext(const OUString& rFind, const FindOptions& rOptions, bool bBackward);
    FindOutcome ReplaceSelection(const OUString& rFind, const OUString& rReplacement,
                                 const FindOptions& rOptions);
    FindOutcome ReplaceAll(const OUString& rFind, const OUString& rReplacement,
                           const FindOptions& rOptions);
    /// The text selected in the tab that is showing, empty when nothing is; a
    /// multi-line selection keeps its line breaks.
    OUString SelectedText() const;

    /// Tools > the line, word and case commands, and Observe Mode.  All of them
    /// work on the tab that is showing and need one, which is what false means;
    /// the ones that change text are refused in observe mode, where the editor
    /// itself refuses them (code/source/editor/codeeditview.hxx).
    bool DoToolCommand(ToolCommand eCommand);

    /// Edit > Folding: fold or unfold blocks in the tab that is showing.  Folding
    /// only changes what is drawn, so it is allowed in observe mode too.
    bool DoFoldCommand(FoldCommand eCommand);
    /// Whether those commands have anything to do in the tab that is showing.
    bool CanFoldAtCaret() const;
    bool CanUnfoldAtCaret() const;
    bool HasFoldableBlocks() const;
    bool HasFoldedBlocks() const;
    /// Whether the tab that is showing is being read rather than edited, which is
    /// what puts the check mark on the menu item and the word in the status bar.
    bool IsObserveMode() const;
    /// Tools > Copy File Path / Copy File Name: the tab's file in the clipboard,
    /// as a file system path or as its last segment.  False when there is nothing
    /// to copy -- an untitled tab's scratch file is not the user's answer.
    bool CopyFileLocation(bool bWholePath);
    /// Tools > Open Containing Folder, which asks the desktop rather than the
    /// editor.  False when there is no folder to open or the desktop refused.
    bool OpenContainingFolder();

    /// Re-reads the editor settings and lays every tab's text out anew.
    void SettingsChanged();

private:
    struct DocumentContent
    {
        std::unique_ptr<weld::Builder> mxBuilder;
        std::unique_ptr<weld::Container> mxRoot;
        std::unique_ptr<code::CodeEditView> mxView;
        OUString msUrl;
        OUString msLabel; ///< what the tab says
        bool bUntitled = false;
    };

    int TabOf(const OUString& rUrl) const;
    DocumentContent* ContentOf(int nDocId);
    /// the tab that is showing, or null with no tab
    DocumentContent* CurrentContent();
    /// the same read-only, for the things that only report on the tab showing
    const DocumentContent* Showing() const;
    /// asks the manager what it has of that document; null when it has nothing
    css::uno::Reference<css::code::document::XTextDocument> DocumentOf(const OUString& rUrl) const;
    /// what the tab's editor holds, whether or not the document was told yet
    OUString TextOf(int nDocId) const;
    /// the lowest "New N" no open tab is using
    sal_Int32 FreeUntitledNumber() const;
    /// writes one tab's document to its file; an untitled one is named first,
    /// which is why closing an untitled tab can end up asking twice
    bool SaveOneDocument(int nDocId);
    /// the one way a tab stops being its own file and becomes rUrl: what Save As
    /// does, and therefore what saving an untitled tab does once it has a name
    bool SaveAsFor(int nDocId, const OUString& rUrl);
    /// an untitled tab looks unsaved while it holds any text at all, whatever
    /// its own file in scratch/ says: what the mark means is "no file you
    /// chose", not "the disk and the text disagree"
    bool IsDirty(const DocumentContent& rContent) const;
    void UpdateTabMark(int nDocId, const DocumentContent& rContent);
    /// the question a tab with unsaved changes asks; RET_YES, RET_NO, RET_CANCEL
    sal_Int32 AskAboutChanges(const OUString& rLabel, bool bUntitled);
    /// the question File > Delete File asks, whose default answer is Cancel: a
    /// delete is the one thing in this menu no snapshot can put back.
    sal_Int32 AskAboutDelete(const OUString& rLabel, const OUString& rUrl);
    bool CloseTabOf(int nDocId, bool bAsk);
    /// makes a tab for a document, opening it if the manager does not have it
    bool OpenTabFor(const OUString& rUrl, const OUString& rLabel, sal_Int32 nPos,
                    bool bUntitled, bool bShow);
    /// where a tab sits in the strip, so that Save As can put its replacement
    /// in the same place
    sal_Int32 PositionOf(int nDocId) const;
    /// Gives a document back the two things that belong to it rather than to its
    /// text: the encoding its bytes are read and written in, and the language the
    /// user chose for it.  A document decides both again the moment it is opened
    /// -- from its bytes and from its name -- so a tab that is made over (a
    /// session put back, a document given a new name) has to be told them again or
    /// it comes back a different document from the one the user left.  An empty
    /// name asks for nothing: no encoding means "judge it again", no mime means
    /// "let the file's name decide", which is what the document already did.
    void ApplyIdentity(const OUString& rUrl, const OUString& rEncoding,
                       const OUString& rMimeType);
    void Tell(const OUString& rMessage) const;
    /// the tabs' strip and the editors in them follow the manager's list
    void SyncWithDocuments();

    virtual void dispose() override;

    DECL_LINK(CloseRequestHdl, int, void);
    DECL_LINK(CurrentDocumentHdl, int, void);

    std::unique_ptr<weld::MDI> mxMDI;
    std::map<int, DocumentContent> maContents;
    std::shared_ptr<code::UiNotifier> mxNotifier;
    rtl::Reference<code::ServiceListener> mxListener;
    /// This panel's two answers about its tabs, for the Window menu; filled in
    /// the constructor and withdrawn in dispose(), which is when scribe::SetTabAccess
    /// stops pointing here.
    TabAccess maTabAccess = { nullptr, nullptr, nullptr };
    std::function<void()> m_aChangedHdl;
    std::function<void(const OUString&)> m_aMessageHdl;
    std::function<OUString()> m_aAskForNameHdl;
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
