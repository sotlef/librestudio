/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <sfx2/chalign.hxx> // SfxChildAlignment, named by CheckAlignment below
#include <sfx2/childwin.hxx>
#include <sfx2/dockwin.hxx>
#include <vcl/timer.hxx>

#include <memory>

namespace weld
{
class Button;
class Label;
class TextView;
}

namespace scribe
{
/** The record of the Output pane in its view frame, registered under
    SID_SCRIBE_RUN_OUTPUT (scribe/inc/scribeids.hxx).  It exists so that the frame can
    keep the pane's place, hide it and bring it back -- the pane itself is
    RunOutputWindow.

    Same two classes for the same two jobs as starmath's SmCmdBoxWrapper and
    SmCmdBoxWindow (starmath/source/view.cxx), which is also what "Code"'s own Output
    dock follows (code/source/sidebar/outputchildwindow.cxx).
*/
class RunOutputChildWindow final : public SfxChildWindow
{
public:
    RunOutputChildWindow(vcl::Window* pParent, sal_uInt16 nId, SfxBindings& rBindings,
                         SfxChildWinInfo& rInfo);

    SFX_DECL_CHILDWINDOW_WITHID(RunOutputChildWindow);
};

/** The pane under the editor that holds what a Run command printed: one line saying
    what is running (or what ran last and what it came back with), the printout, and
    two buttons -- stop the one that is running, throw the printout away.

    The text is not kept here: RunManager holds it, so that hiding the pane is not the
    same thing as losing it and the pane can be thrown away and rebuilt while a command
    is still printing.
*/
class RunOutputWindow final : public SfxDockingWindow
{
public:
    RunOutputWindow(SfxBindings& rBindings, SfxChildWindow& rChildWindow, vcl::Window* pParent);
    virtual ~RunOutputWindow() override;
    virtual void dispose() override;

    virtual void GetFocus() override;

    /// Bottom, and nowhere else: the printout belongs under the text, and a pane of it
    /// down the side would be a second column of nothing to read next to the editor.
    /// Same restriction -- and the same four cases -- as "Code"'s Output dock
    /// (code/source/sidebar/outputdockingwindow.cxx).
    virtual SfxChildAlignment CheckAlignment(SfxChildAlignment eCurrent,
                                             SfxChildAlignment eRequested) override;
    virtual void StateChanged(StateChangedType nStateChange) override;

private:
    /// shows what RunManager has now: the whole printout after a Clear or after output
    /// long enough for the front of it to have gone, the end of it otherwise
    void Refresh();

    DECL_LINK(StopHdl, weld::Button&, void);
    DECL_LINK(ClearHdl, weld::Button&, void);
    DECL_LINK(ScrollHdl, Timer*, void);

    std::unique_ptr<weld::Label> mxWhat;
    std::unique_ptr<weld::Button> mxStop;
    std::unique_ptr<weld::Button> mxClear;
    std::unique_ptr<weld::TextView> mxOutput;

    /// one turn of the main loop, to jump to the bottom of the printout once the
    /// toolkit knows how tall the text it was just given is (see Refresh)
    Timer maScrollTimer;

    /// what of the printout is already in the view, and which generation of it
    sal_uInt64 mnGeneration = 0;
    sal_Int32 mnShown = 0;
    sal_uInt64 mnSinkToken = 0;
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
