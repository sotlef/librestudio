/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include <sal/config.h>

#include <sfx2/app.hxx>
#include <sfx2/objface.hxx>
#include <sfx2/sfxbasemodel.hxx>
#include <sfx2/sfxmodelfactory.hxx>
#include <sfx2/sfxsids.hrc>
#include <tools/globname.hxx>

#include "scribedocshell.hxx"

// The same missing declaration code/source/codedocshell.cxx explains: svidl
// emits an extern for this singleton only when a slot in the reachable .sdi
// subset uses an SfxType0 argument, while the generated scribeslots.hxx below
// still names it as its array terminator.  The definition is in libsfx.
extern SFX2_DLLPUBLIC constinit const SfxType0 aSfxVoidItem_Impl;

#define ShellClass_scribe_DocShell
#include <scribeslots.hxx>

namespace scribe
{

SFX_IMPL_OBJECTFACTORY(DocShell, SvGlobalName(), u"sscribe"_ustr)

// SUPERCLASS: no slots of its own, straight to SfxObjectShell's -- what
// "Code" and basctl do for the same reason (all the real slots are on the view
// shell, see scribeviewshell.cxx).
SFX_IMPL_SUPERCLASS_INTERFACE(scribe_DocShell, SfxObjectShell)

void scribe_DocShell::InitInterface_Impl()
{
    // SfxWorkWindow::UpdateStatusBar_Impl() only dispatches
    // "private:resource/statusbar/statusbar" to the LayoutManager once
    // m_eStatusBarId says a status bar exists at all; the generic id is the
    // presence switch, not a content template -- the items themselves come from
    // scribe/uiconfig/scribe/statusbar/statusbar.xml.
    GetStaticInterface()->RegisterStatusBar(StatusBarId::GenericStatusBar);
}

DocShell::DocShell()
    : SfxObjectShell(
        SfxModelFlags::DISABLE_EMBEDDED_SCRIPTS | SfxModelFlags::DISABLE_DOCUMENT_RECOVERY)
{
    SetPool(&SfxGetpApp()->GetPool());
    // The plain model: Scribe has no persistence of its own to expose through
    // UNO (its files are saved by the document manager, each tab separately),
    // and no document-specific service to add to it.
    SetBaseModel(new SfxBaseModel(this));
}

DocShell::~DocShell() {}

void DocShell::FillClass(SvGlobalName*, SotClipboardFormatId*, OUString*, sal_Int32, bool) const
{
}

void DocShell::Draw(OutputDevice*, const JobSetup&, sal_uInt16, bool) {}

} // namespace scribe

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
