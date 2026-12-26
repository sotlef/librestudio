/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "../project.hxx"

#include <com/sun/star/guide/XFormat.hpp>
#include <com/sun/star/guide/XProject.hpp>
#include <com/sun/star/uno/Reference.hxx>

namespace guide::services
{
css::uno::Reference<css::guide::XFormat> CreateLibreOfficeHelpFormat();
css::uno::Reference<css::guide::XProject>
    CreateProjectFromNative(guide::Project&& rProject, const OUString& rFormatId);
bool SnapshotProjectNative(const css::uno::Reference<css::guide::XProject>& rProject,
                           guide::Project& rOut);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
