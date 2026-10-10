/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <com/sun/star/code/build/CompileSettings.hpp>
#include <com/sun/star/code/build/LinkSettings.hpp>
#include <com/sun/star/code/project/ProjectProperty.hpp>
#include <com/sun/star/code/project/ProjectPropertyPage.hpp>
#include <com/sun/star/uno/XComponentContext.hpp>
#include <rtl/ustring.hxx>

#include <string_view>
#include <vector>

// The property pages every project format shares: how something is compiled
// and linked, shown from what the item says of itself (XCompileSettings,
// XLinkSettings) and what the tool descriptions say of the options.  A format
// supplies the settings; it does not build these pages.
namespace codeservices
{
using Rows = std::vector<css::code::project::ProjectProperty>;
using Pages = std::vector<css::code::project::ProjectPropertyPage>;

/// a row is left out when it has nothing to say
void AddRow(Rows& rRows, const OUString& rName, const OUString& rValue,
            const OUString& rDescription = OUString());
void AddPage(Pages& rPages, const OUString& rPath, const Rows& rRows);
/// several values in one cell; the dialog shows them one to a line
OUString Joined(const std::vector<OUString>& rParts, std::u16string_view aSeparator = u"; ");

/// The Compiler pages.  A file (bFile) is shown against its target: only what
/// departs from the DefaultArguments is emphasized.
void AddCompilePages(const css::uno::Reference<css::uno::XComponentContext>& xContext,
                     const css::uno::Sequence<css::code::build::CompileSettings>& rSettings,
                     bool bFile, Pages& rPages);

/// The Linker pages.
void AddLinkPages(const css::uno::Reference<css::uno::XComponentContext>& xContext,
                  const css::code::build::LinkSettings& rSettings, Pages& rPages);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
