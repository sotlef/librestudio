/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <rtl/ustring.hxx>
#include <sal/types.h>

#include <vector>

class SystemWindow;
namespace weld { class Window; }

namespace code
{
/// What the user's choices change in how the editor works, whatever the toolkit
/// draws it with.  Kept in <UserInstallation>/<program>/settings.json, where
/// <program> is the name of the running application: the editor of codeedit is
/// shared by "Code" and "Scribe", and each keeps its own choices.
struct BehaviorSettings
{
    sal_Int32 nTabWidth = 4;
    bool bInsertSpaces = true;
    /// a new line starts with the indent of the one above
    bool bAutoIndent = true;
    /// ... and one level further after an opening brace
    bool bIndentAfterBrace = true;

    /// what Code opens when it starts
    enum StartupMode : sal_Int32
    {
        /// the start window (recent projects, open, clone, new)
        StartWindow = 0,
        /// the project opened last; the start window when there is none
        MostRecentProject = 1,
        /// the IDE with nothing open
        EmptyEnvironment = 2
    };
    sal_Int32 nOnStartup = StartWindow;
    /// how many projects File > Recent Projects keeps
    sal_Int32 nRecentProjects = 10;
    /// Build, Rebuild and Start save the open documents first
    bool bSaveBeforeBuild = true;
    /// ask before Discard Changes throws a file's changes away
    bool bConfirmDiscard = true;

    /// the state Find in Files comes back with
    OUString aFindLookIn;
    OUString aFindFileTypes;
    /// how Scribe's Find reads what was typed
    enum FindMode : sal_Int32
    {
        FindNormal = 0,
        FindExtended = 1,
        FindRegex = 2
    };
    bool bFindMatchCase = false;
    bool bFindWholeWord = false;
    bool bFindRegex = false;
    sal_Int32 nFindMode = FindNormal;
    bool bFindBackward = false;
    bool bFindWrapAround = true;
    bool bFindPreserveCase = false;
    bool bFindExternal = false;
    bool bFindMisc = false;
    bool bFindSubfolders = true;
    sal_Int32 nFindSelection = 0;
    std::vector<OUString> aFindHistory;
    std::vector<OUString> aReplaceHistory;
    std::vector<OUString> aFileTypesHistory;
};

/// What the user's choices change in how Code looks.  The toolkits differ in
/// fonts, scaling and widgets, so each keeps its own file:
/// <UserInstallation>/code/visual-<toolkit>.json (visual-gtk3.json,
/// visual-qt6.json).
struct VisualSettings
{
    OUString aFontName = u"monospace"_ustr;
    /// in points, 0 is the system's field font size
    sal_Int32 nFontSize = 0;
    bool bLineNumbers = true;
    /// where the dashed vertical line of a foldable block is drawn
    enum FoldGuideStyle : sal_Int32
    {
        /// no guide
        FoldGuidesOff = 0,
        /// just left of the block's indentation column, full header to closing line
        FoldGuidesLeft = 1,
        /// under the first symbol of the header line and above a closing bracket
        FoldGuidesUnderSymbol = 2
    };
    sal_Int32 nFoldGuides = FoldGuidesUnderSymbol;
    /// how the line the caret is on is marked
    enum CurrentLineStyle : sal_Int32
    {
        CurrentLineOff = 0,
        CurrentLineBorder = 1,
        CurrentLineFill = 2
    };
    sal_Int32 nCurrentLine = CurrentLineBorder;
    /// how a tab says its document has unsaved changes
    enum DirtyIndicator : sal_Int32
    {
        /// the name ends in *
        Asterisk = 0,
        /// the tab shows a dot (a circle) beside the name
        Dot = 1
    };
    sal_Int32 nDirtyIndicator = Asterisk;
    bool bCaretBlink = true;
    /// the time the caret is on, and off, in milliseconds
    sal_Int32 nCaretBlinkMs = 530;
};

/// Where a window was and how big, as the user left it.  Kept per toolkit, in
/// <UserInstallation>/code/windows-<toolkit>.json, under a short id of the
/// window (letters and digits).  Dialogs keep only the size: they open
/// centred on their parent.
struct WindowGeometry
{
    sal_Int32 nX = 0;
    sal_Int32 nY = 0;
    sal_Int32 nWidth = 0;
    sal_Int32 nHeight = 0;
    bool bHasPosition = false;
    bool bMaximized = false;
};

/// What a project's session keeps of the editor: the tabs open on its files,
/// in order, each with its caret and the line and column at the top left of the
/// window (not pixels: those mean other things in another toolkit or at another
/// zoom), and the tab that was showing.  A user's, not the project's: it is in
/// the project's .librestudio directory as <project file>.user.json (a .gitignore
/// there keeps it out of the repository), so it goes with the project.
struct SessionDocument
{
    OUString aUrl;
    sal_Int32 nCaretLine = 0;
    sal_Int32 nCaretColumn = 0;
    sal_Int32 nTopLine = 0;
    sal_Int32 nLeftColumn = 0;
};
struct ProjectSession
{
    std::vector<SessionDocument> aDocuments;
    OUString aCurrent;
};

/// The settings files.  A missing, damaged or newer file gives the defaults,
/// a missing key the default of that key; saving writes the whole file.
/// UI thread only.
namespace Settings
{
BehaviorSettings GetBehavior();
void SetBehavior(const BehaviorSettings& rSettings);

VisualSettings GetVisual();
void SetVisual(const VisualSettings& rSettings);

/// false if nothing is kept for the project
bool GetSession(const OUString& rProjectUrl, ProjectSession& rSession);
void SetSession(const OUString& rProjectUrl, const ProjectSession& rSession);

/// false if nothing is kept for the window
bool GetWindowGeometry(const OUString& rId, WindowGeometry& rGeometry);
void SetWindowGeometry(const OUString& rId, const WindowGeometry& rGeometry);

/// A docked window (the sidebar, the Output dock) as the framework describes
/// it: whether it was shown, and its alignment and sizes in the framework's own
/// text form.  Kept with the windows, per toolkit, under "docks".
struct DockState
{
    bool bVisible = true;
    /// the state at the last exit (a sidebar folded by the splitter button is
    /// not remembered folded: the framework does not keep that state reliably)
    OUString aData;
};
bool GetDockState(const OUString& rId, DockState& rState);
void SetDockState(const OUString& rId, const DockState& rState);

/// The main window: put back as it was left (not off every screen, not
/// tiny), and written down; call Restore before showing it, Save before it is
/// destroyed.
void RestoreMainWindow(SystemWindow& rWindow, const OUString& rId);
void SaveMainWindow(const SystemWindow& rWindow, const OUString& rId);

/// A resizable dialog: its size put back before run(), written down after it.
void RestoreDialog(weld::Window& rDialog, const OUString& rId);
void SaveDialog(weld::Window& rDialog, const OUString& rId);
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
