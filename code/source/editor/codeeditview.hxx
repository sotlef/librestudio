/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <com/sun/star/code/core/Position.hpp>
#include <com/sun/star/code/complete/CompletionItem.hpp>
#include <com/sun/star/code/complete/Signature.hpp>
#include <com/sun/star/code/debug/XBreakpointListener.hpp>
#include <com/sun/star/code/core/Range.hpp>
#include <com/sun/star/code/core/Severity.hpp>
#include <com/sun/star/code/document/XTextDocument.hpp>
#include <com/sun/star/code/semantic/SemanticToken.hpp>
#include <tools/link.hxx>
#include <vcl/font.hxx>
#include <vcl/timer.hxx>
#include <vcl/weld/customweld.hxx>

#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

class CommandEvent;
namespace code
{
class UiNotifier;
}

namespace weld
{
class Builder;
class Scrollbar;
class ScrolledWindow;
}

namespace code
{
/// The editor of one document: line numbers on the left, the text coloured by
/// the semantic tokens the analysis service has for it, a caret, a selection,
/// typing.  The text belongs to the document, never to the view: every edit is
/// an XTextDocument::applyEdit, and the view reads the lines back from it.
/// Refresh() is how the view is told that the text or the tokens may have
/// changed behind its back.
///
/// The view is the widget (a weld::CustomWidgetController) and owns the
/// scrolled window it sits in; scrolling is the view's own, in pixels.
///
/// It also asks the analysis for what is wrong with the text (wavy underlines,
/// the message as a tooltip) and the completion service for proposals (a list
/// drawn over the text: Ctrl+Space, or after ".", "->", "::" and a few typed
/// letters).
///
/// Not yet: several carets, IME, wrapping.
class CodeEditView final : public weld::CustomWidgetController
{
public:
    /// rBuilder holds a scrolled window "EditorDocumentContent" with the
    /// drawing area "editview" in it.
    CodeEditView(weld::Builder& rBuilder,
                 css::uno::Reference<css::code::document::XTextDocument> xDocument);
    virtual ~CodeEditView() override;

    /// Whether this host shows the strip in front of the line numbers that carries
    /// breakpoints: a click in it and F9 both ask the debug manager for one, and the
    /// red dot of an existing one is drawn there.  "Code" wants all of that.  A host
    /// with no debugger wants none of it -- the strip is then a column that answers
    /// a click with something the user can neither see nor run, and F9 a key spent
    /// on nothing -- so with this off the editor draws no margin, takes no click in
    /// the place where the margin was, leaves F9 alone and never asks the manager
    /// for its list.  On until told otherwise.
    void SetBreakpointArea(bool bShow);
    bool HasBreakpointArea() const noexcept { return m_bBreakpointArea; }

    /// Code folding: blocks a host can fold in the text the editor shows.  The
    /// ranges come from the text itself -- braces that span lines and blocks
    /// whose lines are indented under the line above -- so a host that wants fold
    /// marks asks for them here.  Folding changes only what is drawn: the text,
    /// the caret positions and every edit keep their own lines, and a caret moved
    /// into a hidden line opens the fold that hid it.  Off until asked for, so a
    /// host with no commands for it (and a margin of its own) is not changed.
    void SetFoldingEnabled(bool bEnabled);
    bool IsFoldingEnabled() const noexcept { return m_bFoldingEnabled; }
    /// Fold (the innermost open block around the caret, then the next one as it
    /// is asked again), unfold the block whose header the caret is on, or fold /
    /// unfold every block.  Each answers whether it changed anything.
    bool Fold();
    bool Unfold();
    bool FoldAll();
    bool UnfoldAll();
    /// Whether the commands above have something to do at the caret/as a whole.
    bool CanFold() const;
    bool CanUnfold() const;
    bool HasFoldingRanges() const { return !m_aFolds.empty(); }
    bool HasFoldedRanges() const;

    /// Reads the text and the tokens again.  Main thread.
    void Refresh();
    /// Scrolls so that the position is in view, and puts the caret there.
    void RevealPosition(const css::code::core::Position& rPosition);
    /// Selects the range, puts the caret at its end, scrolls it into view and takes the focus if asked to.
    void RevealRange(const css::code::core::Range& rRange, bool bTakeFocus);
    /// Replaces the range, as an edit that can be undone, and puts the caret after the new text.
    void ReplaceRange(const css::code::core::Range& rRange, const OUString& rNewText);
    OUString GetText() const;
    /// where the caret is
    css::code::core::Position GetCaret() const { return m_aCaret; }

    // What a status bar counts.  The whole text's length is added up while the
    // text is read apart (Refresh), so that a caret move does not walk the file
    // again; a line break counts for one character wherever these count.
    /// characters of the whole text
    sal_Int32 TextLength() const noexcept { return m_nTextLength; }
    /// lines of the whole text, as many as they are numbered
    sal_Int32 LineCount() const noexcept { return sal_Int32(m_aLines.size()); }
    /// the characters that come before the caret
    sal_Int32 CaretOffset() const;
    /// the selection's characters, and the lines it touches -- both 0 with no
    /// selection, so that a caller can tell "nothing" from "one empty line"
    sal_Int32 SelectedChars() const;
    sal_Int32 SelectedLines() const;

    /// Reads the Tools > Options settings again and lays the text out anew.
    void SettingsChanged();

    enum class LineEnding
    {
        LF,
        CRLF,
        CR,
        Mixed
    };
    enum class IndentStyle
    {
        Spaces,
        Tabs,
        Mixed
    };
    /// what the editor's status area shows
    struct Status
    {
        // as people count: from 1
        sal_Int32 nLine = 1;
        // the character in the line, a tab counting for one
        sal_Int32 nCharacter = 1;
        // the column, a tab counting for as many as it takes to the next stop
        sal_Int32 nColumn = 1;
        // the caret's line begins with white space
        bool bIndented = false;
        LineEnding eLineEnding = LineEnding::LF;
        IndentStyle eIndent = IndentStyle::Spaces;
        bool operator==(const Status&) const = default;
    };
    Status GetStatus() const;
    /// Called, on the main thread, when the status changed.
    void SetStatusHandler(std::function<void()> aHandler) { m_aStatusHdl = std::move(aHandler); }

    /// where the user was in the file: the caret, and what is at the top left
    /// of the window (a line and a column, not pixels)
    struct ViewState
    {
        css::code::core::Position aCaret;
        sal_Int32 nTopLine = 0;
        sal_Int32 nLeftColumn = 0;
    };
    ViewState GetViewState() const;
    /// Puts the caret and the scrolling back, without scrolling to the caret.
    void SetViewState(const ViewState& rState);

    static constexpr int MinZoom = 20;
    static constexpr int MaxZoom = 400;
    /// percent; also changed by Ctrl + mouse wheel
    int GetZoom() const { return m_nZoom; }
    void SetZoom(int nPercent);
    /// Called, on the main thread, whenever the caret moved or the window scrolled: what
    /// a session of the project keeps changed.  Often; it should only note it.
    void SetViewChangedHandler(std::function<void()> aHandler)
    {
        m_aViewChangedHdl = std::move(aHandler);
    }

    /// Called, on the main thread, with the new zoom when the wheel changed it.
    void SetZoomHandler(std::function<void(int)> aHandler) { m_aZoomHdl = std::move(aHandler); }

    /// Rewrites the document's line ends / the white space that begins its
    /// lines.  Undoing does not reach back over it.
    void ConvertLineEndings(LineEnding eTo);
    void ConvertIndentation(bool bToSpaces);

    void TakeFocus() { GrabFocus(); }

    void Undo();
    void Redo();
    void Copy();
    void Cut();
    void Paste();
    void SelectAll();

    /// How Find reads the text it was given: literally, with the extended
    /// escapes (\n, \r, \t, \0, \x..., \u...), or as an ICU regular expression.
    enum class SearchMode
    {
        Normal,
        Extended,
        Regex
    };
    /// What Find and Replace ask of the text: the choices a host's dialog
    /// shows, with wrapping kept here because a search that reaches the end
    /// either starts again from the other side or says it found nothing.
    struct FindOptions
    {
        bool bMatchCase = false;
        bool bWholeWord = false;
        SearchMode eMode = SearchMode::Normal;
        bool bWrapAround = true;
    };
    enum class SearchStatus
    {
        Found,
        NotFound,
        Empty,
        InvalidPattern,
        InvalidReplacement,
        ReadOnly
    };
    struct FindResult
    {
        SearchStatus eStatus = SearchStatus::NotFound;
        css::code::core::Range aRange;
    };
    struct ReplaceResult
    {
        SearchStatus eStatus = SearchStatus::NotFound;
        sal_Int32 nReplaced = 0;
    };
    /// Finds the next match of rFind after the selection (or from the caret when
    /// nothing is selected), or the previous one before it when bBackward.  Does
    /// not move the selection: RevealRange shows the result and selects it.
    FindResult FindNext(const OUString& rFind, const FindOptions& rOptions, bool bBackward) const;
    /// Replaces the selection when it is exactly a match of rFind.
    ReplaceResult ReplaceSelection(const OUString& rFind, const OUString& rReplacement,
                                   const FindOptions& rOptions);
    /// Replaces every match of rFind in the whole text as one undo step.
    ReplaceResult ReplaceAll(const OUString& rFind, const OUString& rReplacement,
                             const FindOptions& rOptions);
    /// The selected text, with a line break between lines; empty when nothing is
    /// selected.
    OUString GetSelectedText() const;

    // The line commands and the case of the text, as calls rather than as keys.
    // They began as the answer to Ctrl+D, Ctrl+Shift+L and the rest of KeyInput,
    // which is why they were private; a menu has to reach them too.  "Code" has no
    // menu of its own for them and goes on using the keys, "Scribe" answers its
    // Tools menu by calling these (scribe/source/scribeviewshell.cxx), and the keys
    // keep working in both -- one body of work, two ways to ask for it.
    void ToggleComment();
    /// The strings that begin a line comment in the language the document is
    /// written in, the one to put in first (Scribe knows them all:
    /// scribe/source/languages.cxx).  Left empty, ToggleComment falls back to the
    /// file name, which is all a host without a language table has.
    void SetLineCommentMarks(std::vector<OUString> aMarks);
    void DuplicateLines();
    void DeleteLines();
    void MoveLines(bool bUp);
    void IndentLines(bool bOut);
    /// The dialog: "Go To Line", the line number typed in.
    void GoToLine();
    /// Puts the caret at a 1-based line and column of the text and brings it into
    /// view, for a host that was handed a place to go rather than a user typing into
    /// a dialog (a Scribe command line: scribe/source/scribeapp.cxx).  Both numbers
    /// are clamped to what the text has, so a line number out of a file that has
    /// since changed opens the file at the line closest to it instead of refusing.
    void ShowPosition(sal_Int32 nLine, sal_Int32 nColumn);
    /// The word the caret is in, as the selection -- what Tools > Select Word
    /// selects, and what repeats extend to the next occurrence.
    void SelectWordAtCaret() { SelectWordAt(m_aCaret); }

    enum class CaseKind
    {
        Upper,
        Lower,
        Invert
    };
    /// The case of what is selected, or of the word at the caret when nothing is
    /// (which is what the Tools rows "UPPER CASE", "lower case" and "Invert Case"
    /// do).  The selection stays selected, so the command can be repeated over it.
    void ChangeCase(CaseKind eKind);

    /// Observe mode: the tab reads and does not take typing; the menu row for it
    /// here is Tools > Observe Mode.  The text can be read, scrolled, searched,
    /// copied and coloured, and nothing typed, pasted, deleted, dragged or undone
    /// changes it.  This is the user's wish about the tab, not the file's permission
    /// bits, and it says so in the status bar -- a reader who cannot type anything
    /// has to be told why.
    void SetObserveMode(bool bObserve) { m_bObserveMode = bObserve; }
    bool IsObserveMode() const { return m_bObserveMode; }

    // weld::CustomWidgetController
    virtual void SetDrawingArea(weld::DrawingArea* pDrawingArea) override;
    virtual void Paint(vcl::RenderContext& rRenderContext, const tools::Rectangle& rRect) override;
    virtual void Resize() override;
    virtual void StyleUpdated() override;
    virtual bool Command(const CommandEvent& rEvent) override;
    virtual bool MouseButtonDown(const MouseEvent& rEvent) override;
    virtual bool MouseMove(const MouseEvent& rEvent) override;
    virtual bool MouseButtonUp(const MouseEvent& rEvent) override;
    virtual bool KeyInput(const KeyEvent& rEvent) override;
    virtual OUString RequestHelp(tools::Rectangle& rHelpArea) override;
    virtual void GetFocus() override;
    virtual void LoseFocus() override;

private:
    using Position = css::code::core::Position;
    using Range = css::code::core::Range;

    // what one edit did, enough to take it back and to do it again
    struct UndoStep
    {
        Position aStart;
        OUString aOld; // what was there
        OUString aNew; // what is there now
        Position aCaretBefore;
        Position aCaretAfter;
        // Part of the same user action as the step before it (one edit per line
        // of a rectangular selection): undone and redone together with it.
        bool bChained = false;
    };

    DECL_LINK(ScrollHdl, weld::ScrolledWindow&, void);
    DECL_LINK(HScrollHdl, weld::Scrollbar&, void);
    DECL_LINK(BlinkHdl, Timer*, void);
    DECL_LINK(DiagnosticsTimerHdl, Timer*, void);

    static void LoadSettings();
    void MeasureFont(vcl::RenderContext& rRenderContext);
    void ConfigureScrollBars();
    // the horizontal bar of the status area follows the window's own
    void SyncHScroll();
    // the caret moved or was used: blinks anew, and the status may have changed
    void CaretMoved();
    void NotifyStatus();
    // width in pixels of the column of line numbers, with its padding
    tools::Long GutterWidth() const;
    // pixel position of the left edge of a text column, in the drawing area
    tools::Long ColumnX(const OUString& rLine, sal_Int32 nColumn) const;
    // visual column (tabs expanded) of a UTF-16 column of a line
    static sal_Int32 VisualColumn(const OUString& rLine, sal_Int32 nColumn);
    // the column whose left edge is nearest to a visual column
    static sal_Int32 ColumnOfVisual(const OUString& rLine, sal_Int32 nVisual);
    static OUString ExpandTabs(const OUString& rLine);

    // geometry of the text itself
    Position PositionAt(const Point& rPoint) const;
    Position ClampPosition(Position aPosition) const;
    static bool Before(const Position& rA, const Position& rB);
    static Position EndOf(const Position& rStart, const OUString& rText);
    OUString TextIn(const Range& rRange) const;
    bool HasSelection() const;
    Range Selection() const; // ordered

    // the caret
    void MoveCaret(Position aPosition, bool bExtend, bool bKeepWantedColumn = false);
    void ScrollInto(const Position& rPosition, bool bCentre);
    void ResetBlink();
    Position WordLeft(Position aPosition) const;
    Position WordRight(Position aPosition) const;
    Position PreviousPosition(const Position& rPosition) const;
    Position NextPosition(const Position& rPosition) const;
    void SelectWordAt(const Position& rPosition);

    // editing; everything goes through Replace
    void Replace(const Range& rRange, const OUString& rNewText, bool bRecord, bool bMerge = false);
    void ShiftTokens(const Range& rRange, const OUString& rNewText);
    void InsertText(const OUString& rText, bool bTyping);
    void DeleteBackward(bool bWord);
    void DeleteForward(bool bWord);
    void InsertNewLine();
    bool HandleKey(const KeyEvent& rEvent);

    // The rectangular selection: the lines between the anchor's and the caret's,
    // in the columns (visual, so beyond the end of short lines too) between
    // m_nAnchorVisual and m_nCaretVisual.  Whatever is typed, pasted or deleted
    // is done on every one of its lines, as one undo step.
    tools::Long VisualX(sal_Int32 nVisual) const;
    sal_Int32 VisualAt(const Point& rPoint) const;
    sal_Int32 RectFirstLine() const;
    sal_Int32 RectLastLine() const;
    sal_Int32 RectLeft() const;
    sal_Int32 RectRight() const;
    void BeginRect();
    void MoveRect(sal_Int32 nLine, sal_Int32 nVisual);
    void CollapseRect();
    // Replaces, on each line, the cells nVLow..nVHigh by the text for that line
    // (one text: the same on all), and leaves a zero-width rectangle at nNewVisual.
    void RectReplace(sal_Int32 nVLow, sal_Int32 nVHigh, const std::vector<OUString>& rTexts,
                     sal_Int32 nNewVisual);
    OUString RectText() const;

    // what the analysis found wrong: where, how far, how bad
    struct Diagnostic
    {
        Position aStart;
        css::code::core::Severity eLevel = css::code::core::Severity_ERROR;
        OUString aMessage;
    };
    // state shared with the threads that ask the services
    struct Async;

    // diagnostics
    void StartDiagnostics();
    void ShiftDiagnostics(const Range& rRange, const OUString& rNewText);
    void ApplyAsync();

    // breakpoints: the debug manager's list, the part in this file
    void ReadBreakpoints();
    void ToggleBreakpointAt(sal_Int32 nLine);
    tools::Long MarginWidth() const;
    tools::Long FoldMarginWidth() const;

    // folding
    struct FoldRange
    {
        sal_Int32 nStart = 0;
        sal_Int32 nEnd = 0;
        bool bFolded = false;
    };
    /// The marks that begin a line comment in this document, for the brace
    /// scanner: the host's table when it gave one, the file name otherwise -- the
    /// same answer ToggleComment works from.
    std::vector<OUString> CommentMarksForDocument() const;
    /// Whether this document is INI, whose folds are its [section] blocks.
    bool IsIniDocument() const;
    void RebuildFolds();
    void RebuildVisibleLines();
    void ShiftFoldedStarts(const Range& rRange, const OUString& rNewText);
    bool IsLineHidden(sal_Int32 nLine) const;
    sal_Int32 RowOfLine(sal_Int32 nLine) const;
    sal_Int32 RowCount() const { return static_cast<sal_Int32>(m_aVisibleLines.size()); }
    const FoldRange* FindFoldAtLine(sal_Int32 nLine) const;
    FoldRange* FindFoldAtLine(sal_Int32 nLine);
    const FoldRange* EnclosingFoldedFold(sal_Int32 nLine) const;
    /// Opens the folds that hide nLine; true when something was opened.
    bool MakeLineVisible(sal_Int32 nLine);
    void ClampCaretToVisible();
    bool ToggleFoldAtLine(sal_Int32 nLine);
    bool FoldAtLine(sal_Int32 nLine);
    bool UnfoldAtLine(sal_Int32 nLine);
    double FoldArm() const;
    double FoldGuideGap() const;
    double FoldTickLength() const;
    void UpdateFoldHover(const Point& rMouse);
    tools::Rectangle FoldEllipsisRect(sal_Int32 nLine) const;
    sal_Int32 FoldLineAtEllipsis(const Point& rMouse) const;

    // the two helpers the line commands above are written with
    void LineSpan(sal_Int32& rFirst, sal_Int32& rLast) const;
    void ReplaceLines(sal_Int32 nFirst, sal_Int32 nLast, const std::vector<OUString>& rLines);
    // brackets
    bool FindMatchingBracket(Position& rBracket, Position& rMatch) const;
    bool TryAutoClose(sal_Unicode cChar);
    // the word under the caret, for highlighting its other occurrences
    OUString WordAtCaret() const;

    // completion
    bool IsWordChar(sal_Unicode c) const;
    Position WordStart(const Position& rPosition) const;
    bool InCode(const Position& rPosition) const;
    void RequestCompletion(const Position& rStart, bool bDelay);
    void CompletionAfterTyping(sal_Unicode cChar);
    void UpdateCompletionFilter();
    void CloseCompletion();
    void AcceptCompletion();
    void MoveCompletionSelection(sal_Int32 nDelta);
    tools::Rectangle CompletionRect() const;

    // signature help: the parameters of the call the caret is in
    struct CallAtCaret
    {
        Position aParen;      // the call's opening parenthesis
        Position aAsk;        // where the provider is asked: just after the paren
        sal_Int32 nParameter; // the one being typed (commas before the caret)
    };
    bool FindCall(CallAtCaret& rCall) const;
    void RequestSignatureHelp();
    void UpdateSignatureHelp();
    void CloseSignatureHelp();
    tools::Rectangle SignatureRect() const;
    size_t SignatureShown() const;

    css::uno::Reference<css::code::document::XTextDocument> m_xDocument;
    std::unique_ptr<weld::ScrolledWindow> m_xScroll;
    std::unique_ptr<weld::Scrollbar> m_xHScroll;
    bool m_bSyncingScroll = false;
    std::unique_ptr<weld::CustomWeld> m_xDrawing;

    std::vector<OUString> m_aLines;
    // the tokens by line, in column order
    std::vector<std::vector<css::code::semantic::SemanticToken>> m_aTokens;
    // Comment and string columns by line, from the editor's own lexical scan:
    // bracket matching and the completion triggers consult it as well as the
    // tokens, because the tokens of a document arrive later on a worker thread.
    std::vector<std::vector<std::pair<sal_Int32, sal_Int32>>> m_aProtectedRanges;
    sal_Int32 m_nMaxColumns = 0;
    // characters of the text, a line break counting for one; added up by Refresh
    sal_Int32 m_nTextLength = 0;
    // The document version of the text this view produced by its own last edit:
    // tokens of an older version are then still the best guess (shifted by the
    // edit), tokens of another text are wrong.
    sal_Int32 m_nOwnVersion = -2;

    Position m_aCaret;
    Position m_aAnchor; // the other end of the selection; equal to the caret if none
    sal_Int32 m_nWantedColumn = 0; // visual, kept over up and down
    bool m_bRect = false;
    sal_Int32 m_nAnchorVisual = 0;
    sal_Int32 m_nCaretVisual = 0;
    bool m_bChain = false; // the next recorded undo step belongs to the one before
    bool m_bObserveMode = false; // nothing may change the text (see SetObserveMode)
    bool m_bDragging = false;
    bool m_bFocused = false;
    bool m_bCaretOn = true;
    AutoTimer m_aBlink;

    std::vector<UndoStep> m_aUndo;
    std::vector<UndoStep> m_aRedo;

    vcl::Font m_aFont;
    tools::Long m_nCharWidth = 0;
    tools::Long m_nLineHeight = 0;
    bool m_bFontMeasured = false;
    bool m_bConfiguring = false;
    bool m_bRevealPending = false;

    int m_nZoom = 100;
    // what to scroll to once the zoomed font is measured: the first line shown
    // and the first column shown, -1 for none
    sal_Int32 m_nZoomTopLine = -1;
    sal_Int32 m_nZoomLeftColumn = 0;
    LineEnding m_eLineEnding = LineEnding::LF;
    IndentStyle m_eIndent = IndentStyle::Spaces;
    std::function<void()> m_aStatusHdl;
    std::function<void()> m_aViewChangedHdl;
    std::function<void(int)> m_aZoomHdl;
    Status m_aLastStatus;
    bool m_bStatusKnown = false;

    std::shared_ptr<Async> m_xAsync;
    std::shared_ptr<UiNotifier> m_xNotifier;
    std::shared_ptr<UiNotifier> m_xBreakpointNotifier;
    css::uno::Reference<css::code::debug::XBreakpointListener> m_xBreakpointListener;
    struct MarkedBreakpoint
    {
        sal_Int32 nLine;
        bool bEnabled;
    };
    std::vector<MarkedBreakpoint> m_aBreakpoints; // of this file
    sal_Int32 m_nExecutionLine = -1; // where the program stands stopped in this file
    std::vector<FoldRange> m_aFolds; // by start line, each with the end it hides
    std::vector<sal_Int32> m_aFoldedStarts; // starts the user folded, kept over edits
    std::vector<sal_Int32> m_aVisibleLines; // visible row -> document line
    std::vector<sal_Int32> m_aLineRows; // document line -> visible row, -1 when hidden
    bool m_bFoldingEnabled = false;
    /// start line of the fold whose chevron or tree line the mouse is over
    sal_Int32 m_nHoverFoldStart = -1;
    /// true while the pointer is over the gutter or a fold ellipsis and shows the arrow
    bool m_bArrowCursor = false;
    /// false in a host that has no breakpoints to show (SetBreakpointArea)
    bool m_bBreakpointArea = true;
    /// what the host's language table says a line comment starts with (empty: the
    /// file name has to answer for it)
    std::vector<OUString> m_aLineCommentMarks;
    Timer m_aDiagnosticsTimer;
    sal_Int32 m_nDiagnosticsVersion = -2; // the version they were last asked for
    std::vector<Diagnostic> m_aDiagnostics;

    bool m_bCompActive = false;
    bool m_bCompPending = false;
    sal_uInt64 m_nCompTicket = 0;
    Position m_aCompStart;        // where the word being completed begins
    Position m_aCompPendingStart; // ... for the request on its way
    std::vector<css::code::complete::CompletionItem> m_aCompAll;
    std::vector<size_t> m_aCompShown; // indices into m_aCompAll
    size_t m_nCompSelected = 0;
    size_t m_nCompTop = 0;

    bool m_bSigActive = false;
    sal_uInt64 m_nSigTicket = 0;
    Position m_aSigParen;       // the call the help is for
    sal_Int32 m_nSigParameter = 0;
    std::vector<css::code::complete::Signature> m_aSignatures;
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
