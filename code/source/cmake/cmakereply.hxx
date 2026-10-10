/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <boost/property_tree/ptree.hpp>

#include <string>
#include <string_view>
#include <vector>

// What is read of CMake's File API reply (cmake-file-api(7)): how a compile
// group of a target is compiled.  Only this library knows CMake; the rest of
// Code gets it through the project's XCompileSettings.
namespace cmakeproj::cmakereply
{
/// a command line fragment ("-O2 -g") as arguments, honouring quotes
std::vector<std::string> SplitWords(std::string_view aFragment);

/// The arguments of a compile group of a target's reply, as the compiler
/// gets them: its flags, the definitions (-DNAME) and the include
/// directories as -Idir and -isystemdir, each one word.
std::vector<std::string> CompileGroupArguments(const boost::property_tree::ptree& rGroup);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
