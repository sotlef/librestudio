/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "cmakereply.hxx"

namespace cmakeproj::cmakereply
{
std::vector<std::string> SplitWords(std::string_view rCommand)
{
    std::vector<std::string> aWords;
    std::string aWord;
    bool bInWord = false;
    char cQuote = 0;
    for (size_t i = 0; i < rCommand.size(); ++i)
    {
        const char c = rCommand[i];
        if (cQuote)
        {
            if (c == cQuote)
                cQuote = 0;
            else if (c == '\\' && cQuote == '"' && i + 1 < rCommand.size())
                aWord += rCommand[++i];
            else
                aWord += c;
        }
        else if (c == '"' || c == '\'')
        {
            cQuote = c;
            bInWord = true;
        }
        else if (c == '\\' && i + 1 < rCommand.size())
        {
            aWord += rCommand[++i];
            bInWord = true;
        }
        else if (c == ' ' || c == '\t' || c == '\n')
        {
            if (bInWord)
                aWords.push_back(std::move(aWord));
            aWord.clear();
            bInWord = false;
        }
        else
        {
            aWord += c;
            bInWord = true;
        }
    }
    if (bInWord)
        aWords.push_back(std::move(aWord));
    return aWords;
}

std::vector<std::string> CompileGroupArguments(const boost::property_tree::ptree& rGroup)
{
    std::vector<std::string> aWords;
    if (auto oFragments = rGroup.get_child_optional("compileCommandFragments"))
        for (const auto& rFragment : *oFragments)
            for (std::string& rWord : SplitWords(rFragment.second.get<std::string>("fragment", "")))
                aWords.push_back(std::move(rWord));
    if (auto oDefines = rGroup.get_child_optional("defines"))
        for (const auto& rDefine : *oDefines)
            aWords.push_back("-D" + rDefine.second.get<std::string>("define", ""));
    if (auto oIncludes = rGroup.get_child_optional("includes"))
        for (const auto& rInclude : *oIncludes)
            // one word, so that the path is not taken for a source file
            aWords.push_back((rInclude.second.get<bool>("isSystem", false) ? "-isystem" : "-I")
                             + rInclude.second.get<std::string>("path", ""));
    return aWords;
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
