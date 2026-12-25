/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <svl/solar.hrc>

// Slot (command) ids of "Scribe", the text editor.  Same rules as
// code/inc/codeids.hxx: #define, because this header doubles as svidl's
// SlotIdFile (scribe/sdi/scribeslots.sdi), whose tokenizer only reads
// "#define NAME (EXPR)" tables; and a range of the 28000-29999 gap that
// include/svl/solar.hrc leaves free, with "Code" taking the bottom of it and
// Scribe the block above -- the two apps are separate processes, but the ids
// live in headers every module includes, so they do not overlap.
#define SID_SCRIBE_START 28200

// File > New (.uno:ScribeNewFile, Ctrl+N): an empty tab with no file behind it
// yet and no name until it is written -- the tab a tabbed editor exists for,
// whose whole point is that it costs nothing to make and nothing to throw away.
#define SID_SCRIBE_NEWFILE (SID_SCRIBE_START + 1)

// File > Open... (.uno:ScribeOpenFile, Ctrl+O) and File > Save As...
// (.uno:ScribeSaveAs).  File > Save is not one of ours: it answers the office's
// own .uno:Save (SID_SAVEDOC), which is what "Code" answers too
// (code/source/codeviewshell.cxx) -- the view shell sits above the object
// shell in the dispatcher's stack, so its answer wins and the model's missing
// persistence is never reached.
#define SID_SCRIBE_OPENFILE (SID_SCRIBE_START + 2)
#define SID_SCRIBE_SAVEAS (SID_SCRIBE_START + 3)

// File > Save All (.uno:ScribeSaveAll, Ctrl+Shift+S, which this module takes
// over the office's Ctrl+Shift+S -- see the scribe block of Accelerators.xcu).
#define SID_SCRIBE_SAVEALL (SID_SCRIBE_START + 4)

// File > Close Tab (.uno:ScribeCloseTab, Ctrl+W, and Ctrl+F4) and Close All Tabs
// (.uno:ScribeCloseAllTabs, Ctrl+Alt+W).  Closing a tab asks about its unsaved
// changes; leaving the application never does -- that is what
// scribe/source/session.cxx is for.
#define SID_SCRIBE_CLOSETAB (SID_SCRIBE_START + 5)
#define SID_SCRIBE_CLOSEALLTABS (SID_SCRIBE_START + 6)

// Window > Next Tab / Previous Tab (.uno:ScribeNextTab, Ctrl+Tab;
// .uno:ScribePreviousTab, Ctrl+Shift+Tab).
#define SID_SCRIBE_NEXTTAB (SID_SCRIBE_START + 7)
#define SID_SCRIBE_PREVIOUS_TAB (SID_SCRIBE_START + 8)

// File > Reload (.uno:ScribeReload): throws the tab's changes away and reads
// the file again.  An untitled tab has no file to read, so the slot is disabled
// there.
#define SID_SCRIBE_RELOAD (SID_SCRIBE_START + 9)

// File > Recent Files (.uno:ScribeRecentFiles): the sub-menu of the files
// Scribe opened last, built by scribe/source/recentfilesmenucontroller.cxx.
#define SID_SCRIBE_RECENTFILES (SID_SCRIBE_START + 10)

// The sub-menu's items carry the file to open as their argument.
#define SID_SCRIBE_ARG_FILEURL (SID_SCRIBE_START + 11)

// File > Recent Files > Open Last Closed File (.uno:ScribeOpenLastClosed,
// Ctrl+Shift+T): reopens the file whose tab was closed last, taking it off the
// stack of closed files (scribe/source/appstate.cxx).
#define SID_SCRIBE_OPENLASTCLOSED (SID_SCRIBE_START + 57)

// The status bar's fields, in the order they stand in the bar
// (scribe/uiconfig/scribe/statusbar/statusbar.xml): the language the text is
// read as, the text's length and line count, where the caret stands, the line
// endings, the encoding -- the five a tabbed editor has along the bottom of its
// window, in that order and at the widths it gives them, because that is the
// strip a user reads without being told to.  All of them are plain
// SfxStringItem states shown by the default SfxStatusBarControl and filled by
// Shell::GetState out of the tab's own answers, so a menu, the highlighting and
// the bar cannot disagree about what a document is.
//
// The first of them does double duty on purpose.  A strip of fixed fields has
// nowhere to say anything, because nothing in it answers a command in words;
// Scribe does, so its say goes over the language for as long as it stands
// (Shell::SetStatusMessage) and the language returns when the message does --
// which is why this one field, and not a sixth, carries the message.
#define SID_SCRIBE_STATUS_LANGUAGE (SID_SCRIBE_START + 12)
#define SID_SCRIBE_STATUS_POSITION (SID_SCRIBE_START + 13)
#define SID_SCRIBE_STATUS_SIZE (SID_SCRIBE_START + 14)
#define SID_SCRIBE_STATUS_LINEENDING (SID_SCRIBE_START + 38)
#define SID_SCRIBE_STATUS_ENCODING (SID_SCRIBE_START + 39)

// The two sub-menus a plain text editor is nothing without: the language to
// colour the text as ("Язык"/Syntax) and the encoding the file's bytes are in
// ("Кодировки").  Both are filled by scribe/source/menuctrollers.cxx, which is
// what makes them lists rather than a dozen commands written out four times
// over: the items have to carry the language or the encoding with them, and --
// which is the reason for the controller and not for a slot per item -- a
// slot's StateMethod is asked with nothing but its own id in the item set
// (SfxShell::GetSlotState), so one slot shared by many items can never say
// which of them is the one that is on.
#define SID_SCRIBE_LANGUAGE_MENU (SID_SCRIBE_START + 15)
#define SID_SCRIBE_ENCODING_MENU (SID_SCRIBE_START + 16)

// What choosing one of those items does: XTextDocument::ForcedMimeType and
// ::Encoding.  Convert (setEncoding) keeps the text and changes only what a save
// writes; reloadAsEncoding reads the file's bytes over again as the chosen
// encoding, which is what a file that came in unreadable needs.  Neither of them
// is a command: the controller answers them itself, through the document
// manager, the way "Code" opens a recent project from its own sub-menu
// (code/source/recentprojectsmenucontroller.cxx).

// Encoding > Reopen with Encoding...: the chooser for the encoding to read the
// file over as.  It is a dialog rather than a second list in the menu because a
// controller cannot put a sub-menu inside the menu it fills itself -- and it is a
// command rather than the controller's own business because the dialog belongs
// to the shell, which is the one that knows which tab is showing and where its
// window is.
#define SID_SCRIBE_REOPEN_ENCODING (SID_SCRIBE_START + 17)

// Tools: the line and word commands the editor already answers with keys, asked
// another way (see the block in code/source/editor/codeeditview.hxx that went from
// private to public for this menu), and the case of the text.
#define SID_SCRIBE_GOTOLINE (SID_SCRIBE_START + 18)
#define SID_SCRIBE_DUPLICATELINE (SID_SCRIBE_START + 19)
#define SID_SCRIBE_DELETELINE (SID_SCRIBE_START + 20)
#define SID_SCRIBE_SELECTWORD (SID_SCRIBE_START + 21)
#define SID_SCRIBE_UPPERCASE (SID_SCRIBE_START + 22)
#define SID_SCRIBE_LOWERCASE (SID_SCRIBE_START + 23)
#define SID_SCRIBE_INVERTCASE (SID_SCRIBE_START + 24)

// Tools > Observe Mode: the tab may be read but not changed
// (XTextDocument-adjacent, but it is the view's own wish: nothing about the file
// changes).  It is shown in the status bar, which is why turning it is a command
// with a state rather than a key nobody notices having pressed.
#define SID_SCRIBE_OBSERVMODE (SID_SCRIBE_START + 25)

// Tools > Copy File Path / Copy File Name / Open Containing Folder, the three
// things a user asks an editor about a file rather than about its text.  The two
// copies need a tab with a file of its own -- an untitled one has no path to copy,
// only the scratch file Scribe keeps it in, which is not the user's answer.
#define SID_SCRIBE_COPYFILEPATH (SID_SCRIBE_START + 26)
#define SID_SCRIBE_COPYFILENAME (SID_SCRIBE_START + 27)
#define SID_SCRIBE_OPENFILEDIR (SID_SCRIBE_START + 28)

// Run: the command line the user types, and doing the same one again.  Neither
// one is the debugging work the DebugManager does -- what runs here is whatever
// the user typed, from the folder of the tab that is showing, with its output
// shown in a window of its own.  Reusing the debug stack was measured and does
// not fit: what hears XDebugManager::requestLaunch is Code's own sidebar panel
// (code/source/sidebar/debugpanel.cxx), and Scribe has no sidebar.
#define SID_SCRIBE_RUN (SID_SCRIBE_START + 29)
#define SID_SCRIBE_RETRUN (SID_SCRIBE_START + 30)

// The title of the Run menu itself.  Its two items are fixed, so this one needs no
// controller behind it the way Syntax and Encoding do -- a StateMethod alone is
// enough for the framework to put a top-level menu with a written-out list on the
// bar (the same shape as "Code" uses for a menu whose items it does not build).
#define SID_SCRIBE_RUN_MENU (SID_SCRIBE_START + 31)

// Run > Output: the pane under the editor that holds what the command printed
// (scribe/source/runoutputwindow.cxx), and the item that shows and hides it.  The id
// is also the SfxChildWindow's own id, because that is what SfxViewFrame keys a
// docking window by -- starmath's SID_CMDBOXWINDOW is the same arrangement: one id
// for the command, the child window and the window (starmath/source/view.cxx).
#define SID_SCRIBE_RUN_OUTPUT (SID_SCRIBE_START + 32)

// Macros: the Macro menu, built on recording rather than on a programming
// language.  What a macro holds is the list of commands the user asked for while
// the recorder was on -- every one of them a .uno: name this shell already
// answers, so playing a macro back is asking for the same commands again in the
// same order (scribe/source/macromanager.cxx).  That is also why none of the
// office's scripting stack is involved: the Basic provider and the QuickJS one
// run programs, and a macro here is not a program but a recording.
#define SID_SCRIBE_MACRO_MENU (SID_SCRIBE_START + 33)

// Macros > Record / Stop Recording: one command with a tick, because that is how
// the user knows which of the two the next press will be.  Ctrl+Shift+R, in the
// Ctrl+Shift+ family the rest of this menu's keys stand in.
#define SID_SCRIBE_MACRO_RECORD (SID_SCRIBE_START + 34)

// Macros > Replay: the commands of the last recording, in order.  Ctrl+Shift+P.
// A macro saved under a name is run from Macros > Manage Macros, where the user
// can see which one they are choosing; this one is the "do that again" key.
#define SID_SCRIBE_MACRO_PLAY (SID_SCRIBE_START + 35)

// Macros > Save Recording: gives the last recording a name, which is what makes
// it survive.  Ctrl+Shift+M, because Ctrl+Shift+S already means Save All in this
// module.
#define SID_SCRIBE_MACRO_SAVE (SID_SCRIBE_START + 36)

// Macros > Manage Macros: the saved ones listed, to run or to throw away.
#define SID_SCRIBE_MACRO_MANAGE (SID_SCRIBE_START + 37)

// --- Options (the menu between Syntax and Tools) --------------------------------
//
// The title of the menu and the one command that stands in it.  The choices
// themselves are not menu items any more: they are in the settings dialog "Code"
// has, which this command opens.  A tick in a menu can say yes or no about one
// setting and nothing about the others next to it, and the user has to hold the
// whole picture in their head; the dialog shows a group of the choices at once, so
// the width of a tab is seen beside whether the Tab key types spaces, and the
// family beside the size.  What is unchanged is where each choice lives: the same
// settings.json and visual-<toolkit>.json the editor reads at startup (see
// code/source/settings.hxx), so the dialog and a hand edit of those files are one
// thing asked in two ways.
//
// The tree of pages is scribe/source/optionspages.cxx; the dialog that shows it is
// the one code/source/optionsdialog.cxx holds for both applications.
#define SID_SCRIBE_OPTIONS_MENU (SID_SCRIBE_START + 40)

// Options > Options...: the dialog named for the work it does.  Nothing to answer
// for a tick and nothing to record -- a macro that opened a settings window would
// leave the user looking at it, which is why this one is not Toggle and is
// NoRecord, same as the settings it replaced.
#define SID_SCRIBE_OPTIONS (SID_SCRIBE_START + 41)

// Window > Windows...: the dialog that lists every open tab and lets the user
// bring one forward, write it, or close it.  The menu above it names the first
// nine itself (scribe/source/windowmenucontroller.cxx); this is where the rest are
// reached, and the reason the menu can stop at nine (code/inc/codeids.hxx's
// SID_CODE_WINDOWS is the same arrangement on the other side).
#define SID_SCRIBE_WINDOWS (SID_SCRIBE_START + 42)

// --- Tools: the line work the editor already answers with a key -----------------
//
// Every body below is one code/source/editor/codeeditview.cxx has and answers by
// key of its own already: Ctrl+/ to comment a line, Alt+Up and Alt+Down to move
// one, Tab and Shift+Tab to change a block's indent (see HandleKey there).  These
// rows are for the user who does not know the key, and they ask for the same body
// the key asks for, which is the only way a menu and a key keep agreeing.
//
// No accelerator is written for any of them, deliberately.  The editor takes those
// keys itself, from inside the text, where it knows what a Tab means with a
// rectangular selection and what Alt+Down means at the first line; a config binding
// would take the key out of its hands and hand it to the framework instead, which
// knows neither of those things.
#define SID_SCRIBE_TOGGLECOMMENT (SID_SCRIBE_START + 43)
#define SID_SCRIBE_MOVELINEUP (SID_SCRIBE_START + 44)
#define SID_SCRIBE_MOVELINEDOWN (SID_SCRIBE_START + 45)
#define SID_SCRIBE_INDENTBLOCK (SID_SCRIBE_START + 46)
#define SID_SCRIBE_OUTDENTBLOCK (SID_SCRIBE_START + 47)

// Tools > TAB to Space / Space to TAB, done to the whole tab: the white space
// that begins every line, written over.  Undo does not reach back over it, because
// the conversion goes through XTextDocument::setText the same way the line endings
// do -- the same honest limit ConvertIndentation in the editor's header says of
// itself.
#define SID_SCRIBE_TABTOSPACE (SID_SCRIBE_START + 48)
#define SID_SCRIBE_SPACETOTAB (SID_SCRIBE_START + 49)

// Tools > Zoom In / Zoom Out / Reset Zoom: the editor's own percent, the one
// Ctrl+wheel moves by a notch of 10 (see CodeEditView::Command there, and MinZoom
// and MaxZoom for how far it goes).  Again no key, and here for a second reason:
// Ctrl+wheel is what everyone already does, and a Ctrl+plus bound here would only
// be a third way to do it, with a key that means something else on a keyboard
// where plus needs Shift.
#define SID_SCRIBE_ZOOMIN (SID_SCRIBE_START + 50)
#define SID_SCRIBE_ZOOMOUT (SID_SCRIBE_START + 51)
#define SID_SCRIBE_ZOOMRESET (SID_SCRIBE_START + 52)

// --- File: the two ways of closing that are neither "this tab" nor "every tab" ----
//
// Neither is a combination of the two that exist: Close All But Active keeps the
// tab the user is working in while it clears the ones that were opened on the way
// there, and Close All Saved closes the ones that cannot lose anything and leaves
// the ones that can -- which is the answer to "I want the screen quieter" without
// the price of Close All, a question per dirty tab.
// Close All But Active asks per tab, the way closing one dirty tab asks; Close All
// Saved asks nothing at all, since by its own definition there is nothing to ask
// about.  Neither is bound to a key: Ctrl+W and the tab's own button already close,
// and a key that closes several windows at once is not one to leave unlabelled.
#define SID_SCRIBE_CLOSEALLBUT (SID_SCRIBE_START + 53)
#define SID_SCRIBE_CLOSEALLSAVED (SID_SCRIBE_START + 54)

// File > Rename... and File > Delete File..., the two things a user does to a file
// that are not writing it.  Rename leaves the file's bytes alone and carries the tab
// across (EditorPanel::RenameCurrentDocument says why that is not Save As); Delete
// takes the file off the disk, which nothing in Scribe can put back -- no trash
// folder and no snapshot of a file the user threw away -- so it asks one question
// whose default answer is Cancel.  Both need a tab that has a file of its own, which
// is what greys them over an untitled one rather than refusing after the click.
#define SID_SCRIBE_RENAMEFILE (SID_SCRIBE_START + 55)
#define SID_SCRIBE_DELETEFILE (SID_SCRIBE_START + 56)

// --- Edit: Find and Replace -------------------------------------------------
//
// Find opens the dialog on the last search (or on what is selected), Replace
// opens the same dialog with the replace field in front; Find Next and Find
// Previous repeat the last search without opening it.  Find is available in
// observe mode, where the text can be read and searched; Replace is not,
// because it would change the text that being observed forbids changing.
#define SID_SCRIBE_FIND (SID_SCRIBE_START + 58)
#define SID_SCRIBE_FINDNEXT (SID_SCRIBE_START + 59)
#define SID_SCRIBE_FINDPREVIOUS (SID_SCRIBE_START + 60)
#define SID_SCRIBE_REPLACE (SID_SCRIBE_START + 61)

// --- Edit > Folding ---------------------------------------------------------
//
// Fold hides the body of the block at the caret, Unfold shows the block whose
// header the caret is on, and the two whole-document commands fold or show every
// block.  The arrows in the gutter do the same thing with the mouse for one
// block.  Folding changes only what is drawn, so these stay available in observe
// mode; their keys (Ctrl+Shift+[ and Ctrl+Shift+]) are in Accelerators.xcu.
#define SID_SCRIBE_FOLD (SID_SCRIBE_START + 62)
#define SID_SCRIBE_UNFOLD (SID_SCRIBE_START + 63)
#define SID_SCRIBE_FOLDALL (SID_SCRIBE_START + 64)
#define SID_SCRIBE_UNFOLDALL (SID_SCRIBE_START + 65)
#define SID_SCRIBE_FOLDING_MENU (SID_SCRIBE_START + 66)

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
