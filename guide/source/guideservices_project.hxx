/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "guideproject.hxx"

#include <com/sun/star/guide/XGuideFormat.hpp>
#include <com/sun/star/guide/XGuideProject.hpp>
#include <com/sun/star/uno/Reference.hxx>

namespace guideservices
{
css::uno::Reference<css::guide::XGuideFormat> CreateLibreOfficeHelpFormat();
css::uno::Reference<css::guide::XGuideProject>
    CreateProjectFromNative(guide::GuideProject&& rProject, const OUString& rFormatId);
bool SnapshotProjectNative(const css::uno::Reference<css::guide::XGuideProject>& rProject,
                           guide::GuideProject& rOut);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
