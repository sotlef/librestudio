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

#include "guidedocshell.hxx"

extern SFX2_DLLPUBLIC constinit const SfxType0 aSfxVoidItem_Impl;

#define ShellClass_guide_DocShell
#include <guideslots.hxx>

namespace guide
{
SFX_IMPL_OBJECTFACTORY(DocShell, SvGlobalName(), u"sguide"_ustr)

SFX_IMPL_SUPERCLASS_INTERFACE(guide_DocShell, SfxObjectShell)

void guide_DocShell::InitInterface_Impl()
{
    GetStaticInterface()->RegisterStatusBar(StatusBarId::GenericStatusBar);
}

DocShell::DocShell()
    : SfxObjectShell(
        SfxModelFlags::DISABLE_EMBEDDED_SCRIPTS | SfxModelFlags::DISABLE_DOCUMENT_RECOVERY)
{
    SetPool(&SfxGetpApp()->GetPool());
    SetBaseModel(new SfxBaseModel(this));
}

DocShell::~DocShell() {}

void DocShell::FillClass(SvGlobalName*, SotClipboardFormatId*, OUString*, sal_Int32, bool) const {}

void DocShell::Draw(OutputDevice*, const JobSetup&, sal_uInt16, bool) {}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
