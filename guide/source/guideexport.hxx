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

#include <functional>
#include <map>
#include <set>
#include <vector>

namespace guide
{
enum class ExportFormat
{
    HtmlMulti,
    HtmlSingle,
    Markdown,
    Epub,
    Pdf,
    Odt,
    Docx,
    QtHelp
};

struct ExportOptions
{
    ExportFormat eFormat = ExportFormat::HtmlMulti;
    std::vector<OUString> aIncluded;
};

struct ExportContext
{
    const GuideProject& rProject;
    const std::vector<const GuideTopic*>& rOrder;
    const std::set<OUString>& rIncluded;
    const std::map<OUString, OUString>& rBodies;
};

std::vector<OUString> DefaultExportSelection(const GuideProject& rProject);
bool CollectExportTopics(const GuideProject& rProject, const std::vector<OUString>& rSelected,
                         std::vector<const GuideTopic*>& rOrder, std::set<OUString>& rIncluded,
                         OUString& rError);
std::function<OUString(const OUString&)> TopicLinkResolver(ExportFormat eFormat);

bool ExportHtmlFiles(const ExportContext& rContext, const OUString& rIndexUrl, bool bSingle,
                     OUString& rError);
bool ExportMarkdownFile(const ExportContext& rContext, const OUString& rFileUrl, OUString& rError);
bool ExportEpubFile(const ExportContext& rContext, const OUString& rFileUrl, OUString& rError);
bool ExportDocumentFile(const ExportContext& rContext, const OUString& rFileUrl,
                        ExportFormat eFormat, OUString& rError);
bool ExportQtHelpFile(const ExportContext& rContext, const OUString& rFileUrl, OUString& rError);
bool PrintDocument(const ExportContext& rContext, OUString& rError);
bool ConvertWithWriter(const OUString& rInUrl, const OUString& rOutUrl, const OUString& rStoreFilter,
                       OUString& rError);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
