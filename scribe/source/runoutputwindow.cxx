/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "runoutputwindow.hxx"

#include "runmanager.hxx"

#include <scribeids.hxx>

#include <sfx2/bindings.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Button.hxx>
#include <vcl/weld/Label.hxx>
#include <vcl/weld/TextView.hxx>
#include <vcl/weld/Widget.hxx>
#include <vcl/weld/Window.hxx>

namespace scribe
{
SFX_IMPL_DOCKINGWINDOW_WITHID(RunOutputChildWindow, SID_SCRIBE_RUN_OUTPUT);

RunOutputChildWindow::RunOutputChildWindow(vcl::Window* pParent, sal_uInt16 nId,
                                           SfxBindings& rBindings, SfxChildWinInfo& rInfo)
    : SfxChildWindow(pParent, nId)
{
    VclPtr<RunOutputWindow> pWindow
        = VclPtr<RunOutputWindow>::Create(rBindings, *this, pParent);
    SetWindow(pWindow);
    // The bottom, where the printout of a command belongs -- under the text it
    // came from, not beside it.
    SetAlignment(SfxChildAlignment::BOTTOM);
    pWindow->Initialize(rInfo);
}

RunOutputWindow::RunOutputWindow(SfxBindings& rBindings, SfxChildWindow& rChildWindow,
                                 vcl::Window* pParent)
    : SfxDockingWindow(rBindings, &rChildWindow, pParent, u"RunOutputBox"_ustr,
                       u"scribe/ui/runoutput.ui"_ustr)
    , mxWhat(m_xBuilder->weld_label(u"what"_ustr))
    , mxStop(m_xBuilder->weld_button(u"stop"_ustr))
    , mxClear(m_xBuilder->weld_button(u"clear"_ustr))
    , mxOutput(m_xBuilder->weld_text_view(u"output"_ustr))
    , maScrollTimer("scribe RunOutputWindow follow tail")
{
    // the title the pane carries when a user drags it out of the window
    SetText(u"Output"_ustr);

    mxOutput->set_monospace(true);
    mxOutput->set_word_wrap(true);
    // Nothing here is for typing into: the printout is what a command said, and a
    // caret in it would only be a promise that does not keep.
    mxOutput->set_editable(false);
    mxStop->set_sensitive(false);
    mxStop->connect_clicked(LINK(this, RunOutputWindow, StopHdl));
    mxClear->connect_clicked(LINK(this, RunOutputWindow, ClearHdl));
    maScrollTimer.SetTimeout(60);
    maScrollTimer.SetInvokeHandler(LINK(this, RunOutputWindow, ScrollHdl));

    // The height of the pane the first time it is ever opened.  Initialize() takes
    // GetOutputSizePixel() as the splitter size, and a window that has never been
    // laid out is 0x0, so without this the bottom dock comes up as a line a user has
    // to drag open -- and has to do it again next session.  The same reason
    // code/source/sidebar/outputdockingwindow.cxx gives for the same call.
    SetOutputSizePixel(Size(600, 200));

    mnSinkToken = RunManager::Get().SetSink([this] { Refresh(); });
    Refresh();
}

RunOutputWindow::~RunOutputWindow() { disposeOnce(); }

void RunOutputWindow::dispose()
{
    // Before the window goes, so that nothing can call the sink over a half-torn-down
    // pane -- and only if the registration is still ours, which is what the token is
    // for: a pane that is on its way out must not unsubscribe the one that replaced it.
    RunManager::Get().ClearSink(mnSinkToken);
    mnSinkToken = 0;
    maScrollTimer.Stop();
    mxOutput.reset();
    mxClear.reset();
    mxStop.reset();
    mxWhat.reset();
    SfxDockingWindow::dispose();
}

void RunOutputWindow::GetFocus()
{
    // A pane you can click into should take the click somewhere sensible.  The output
    // cannot be typed into, but it can be scrolled and selected in, which is what
    // reading a long printout is.
    if (mxOutput)
        mxOutput->grab_focus();
}

SfxChildAlignment RunOutputWindow::CheckAlignment(SfxChildAlignment eCurrent,
                                                  SfxChildAlignment eRequested)
{
    switch (eRequested)
    {
        case SfxChildAlignment::BOTTOM:
        case SfxChildAlignment::LOWESTBOTTOM:
        case SfxChildAlignment::HIGHESTBOTTOM:
        case SfxChildAlignment::NOALIGNMENT:
            return eRequested;
        default:
            return eCurrent;
    }
}

void RunOutputWindow::StateChanged(StateChangedType nStateChange)
{
    SfxDockingWindow::StateChanged(nStateChange);
    // starmath's command window does this for the same reason (starmath/source/
    // view.cxx): a docked window that is being shown for the first time has its weld
    // content laid out before it has a size, so without a Resize here the pane comes
    // up with the printout in a box of the wrong height until the next resize.
    if (nStateChange == StateChangedType::InitShow)
        Resize();
}

IMPL_LINK_NOARG(RunOutputWindow, StopHdl, weld::Button&, void)
{
    RunManager::Get().Stop();
    // The line saying that it stopped comes with the process's own end, from the
    // manager's timer; this only takes the button out of reach so it cannot be
    // pressed twice for one run.
    mxStop->set_sensitive(false);
}

IMPL_LINK_NOARG(RunOutputWindow, ClearHdl, weld::Button&, void)
{
    RunManager::Get().Clear();
}

void RunOutputWindow::Refresh()
{
    RunManager& rRun = RunManager::Get();
    const OUString& rText = rRun.Text();

    mxWhat->set_label(rRun.Headline());
    mxStop->set_sensitive(rRun.IsRunning());

    // The view is only ever behind the text, never ahead of it, so one comparison says
    // whether the end has to be appended or the whole thing laid out again.  Clear()
    // moves the generation, and so does output long enough for the front of it to
    // have been dropped (RunManager::Append), which is the only other way the text can
    // stop being what this one was extended from.
    const bool bWhole = rRun.Generation() != mnGeneration || rText.getLength() < mnShown;
    if (!bWhole && rText.getLength() == mnShown)
        return;

    // Stay where the user was, unless they were already at the bottom: a printout that
    // yanks the view down every 120 ms cannot be read while it is still coming.
    bool bAtBottom = true;
    const sal_Int32 nValue = mxOutput->vadjustment_get_value();
    const sal_Int32 nUpper = mxOutput->vadjustment_get_upper();
    const sal_Int32 nPage = mxOutput->vadjustment_get_page_size();
    if (nUpper > nPage)
        bAtBottom = nValue + nPage >= nUpper - 2;

    // The whole text each time rather than the tail appended in place: weld has no
    // append on a view a user cannot type into, and RunManager caps the printout, so
    // what is re-laid out is bounded.
    mxOutput->set_text(rText);
    mnGeneration = rRun.Generation();
    mnShown = rText.getLength();
    if (bAtBottom)
    {
        // Deferred by one turn of the main loop, deliberately.  A text view only knows
        // how tall the text it has just been given is once the toolkit has laid it out,
        // and asking the scrollbar where its bottom is immediately after set_text
        // answers with the height of the text that was there a moment ago -- which
        // measured, on a second run, as the pane staying showing the first block while
        // its own headline had moved on to the second.
        maScrollTimer.Start();
    }
}

IMPL_LINK_NOARG(RunOutputWindow, ScrollHdl, Timer*, void)
{
    maScrollTimer.Stop();
    if (!mxOutput)
        return;
    mxOutput->vadjustment_set_value(mxOutput->vadjustment_get_upper());
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
