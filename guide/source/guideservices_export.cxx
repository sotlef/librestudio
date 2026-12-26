/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideservices_common.hxx"

#include "guideexport.hxx"
#include "guidetemplate.hxx"

#include <com/sun/star/guide/XGuideExportRegistry.hpp>
#include <com/sun/star/guide/XGuideExporter.hpp>
#include <com/sun/star/guide/XGuidePrinter.hpp>
#include <com/sun/star/io/IOException.hpp>
#include <cppuhelper/implbase.hxx>
#include <com/sun/star/uno/XComponentContext.hpp>

#include <algorithm>
#include <initializer_list>
#include <map>
#include <set>
#include <vector>

using namespace css;
using namespace css::guide;
namespace nat = ::guide;

namespace guideservices
{
namespace
{
struct ExporterInfo
{
    const char* pId;
    const char* pDisplayName;
    const char* pDefaultFile;
    std::initializer_list<const char*> aExtensions;
    nat::ExportFormat eFormat;
};

const ExporterInfo* FindExporterInfo(const OUString& rId)
{
    static const ExporterInfo aInfos[] = {
        { "html", "HTML site (multi-page)", "index.html", { "html", "htm" },
          nat::ExportFormat::HtmlMulti },
        { "html-single", "HTML page (single page)", "index.html", { "html" },
          nat::ExportFormat::HtmlSingle },
        { "pdf", "PDF", "guide.pdf", { "pdf" }, nat::ExportFormat::Pdf },
        { "odt", "ODT", "guide.odt", { "odt" }, nat::ExportFormat::Odt },
        { "docx", "DOCX", "guide.docx", { "docx" }, nat::ExportFormat::Docx },
        { "epub", "EPUB", "guide.epub", { "epub" }, nat::ExportFormat::Epub },
        { "markdown", "Markdown", "guide.md", { "md", "markdown" },
          nat::ExportFormat::Markdown },
        { "qch", "Qt Help (.qch)", "guide.qch", { "qch" }, nat::ExportFormat::QtHelp },
    };
    for (const ExporterInfo& rInfo : aInfos)
    {
        if (OUString::createFromAscii(rInfo.pId) == rId)
            return &rInfo;
    }
    return nullptr;
}

void ThrowIoError(const OUString& rMessage)
{
    io::IOException aException;
    aException.Message = rMessage;
    throw aException;
}

std::map<OUString, OUString>
    RenderBodies(const nat::GuideProject& rProject, const std::vector<const nat::GuideTopic*>& rOrder,
                 nat::ExportFormat eFormat)
{
    std::map<OUString, OUString> aBodies;
    const auto aResolver = nat::TopicLinkResolver(eFormat);
    for (const nat::GuideTopic* pTopic : rOrder)
    {
        const OUString aExpanded
            = nat::ExpandTemplateText(pTopic->aContent, rProject, *pTopic);
        const auto aParas = nat::content::ParseMarkdown(aExpanded);
        aBodies[pTopic->aId] = nat::content::RenderHtml(aParas, aResolver);
    }
    return aBodies;
}

void ExportProject(const uno::Reference<XGuideProject>& xProject, const OUString& rOutputUrl,
                   const uno::Sequence<OUString>& rTopicIds, nat::ExportFormat eFormat)
{
    if (!xProject.is())
        ThrowIoError(u"Cannot export the project"_ustr);
    nat::GuideProject aProject;
    SnapshotProject(xProject, aProject);
    if (aProject.Topics().empty())
        ThrowIoError(u"The project has no topics"_ustr);
    std::vector<OUString> aSelected;
    aSelected.reserve(static_cast<size_t>(rTopicIds.getLength()));
    for (const auto& rId : rTopicIds)
        aSelected.push_back(rId);
    std::vector<const nat::GuideTopic*> aOrder;
    std::set<OUString> aIncluded;
    OUString aError;
    if (!nat::CollectExportTopics(aProject, aSelected, aOrder, aIncluded, aError))
        ThrowIoError(aError);
    std::map<OUString, OUString> aBodies;
    if (eFormat != nat::ExportFormat::Markdown)
        aBodies = RenderBodies(aProject, aOrder, eFormat);
    const nat::ExportContext aContext{ aProject, aOrder, aIncluded, aBodies };
    bool bOk = false;
    switch (eFormat)
    {
        case nat::ExportFormat::HtmlMulti:
            bOk = nat::ExportHtmlFiles(aContext, rOutputUrl, false, aError);
            break;
        case nat::ExportFormat::HtmlSingle:
            bOk = nat::ExportHtmlFiles(aContext, rOutputUrl, true, aError);
            break;
        case nat::ExportFormat::Markdown:
            bOk = nat::ExportMarkdownFile(aContext, rOutputUrl, aError);
            break;
        case nat::ExportFormat::Epub:
            bOk = nat::ExportEpubFile(aContext, rOutputUrl, aError);
            break;
        case nat::ExportFormat::Pdf:
        case nat::ExportFormat::Odt:
        case nat::ExportFormat::Docx:
            bOk = nat::ExportDocumentFile(aContext, rOutputUrl, eFormat, aError);
            break;
        case nat::ExportFormat::QtHelp:
            bOk = nat::ExportQtHelpFile(aContext, rOutputUrl, aError);
            break;
    }
    if (!bOk)
        ThrowIoError(aError.isEmpty() ? u"Cannot export the project"_ustr : aError);
}

class ExporterImpl final : public cppu::WeakImplHelper<XGuideExporter>
{
public:
    explicit ExporterImpl(const ExporterInfo& rInfo)
        : m_aId(OUString::createFromAscii(rInfo.pId))
        , m_aDisplayName(OUString::createFromAscii(rInfo.pDisplayName))
        , m_aDefaultFile(OUString::createFromAscii(rInfo.pDefaultFile))
        , meFormat(rInfo.eFormat)
    {
        for (const char* pExt : rInfo.aExtensions)
            m_aExtensions.push_back(OUString::createFromAscii(pExt));
    }

    OUString SAL_CALL getId() override { return m_aId; }
    OUString SAL_CALL getDisplayName() override { return m_aDisplayName; }
    OUString SAL_CALL getDefaultFileName() override { return m_aDefaultFile; }
    uno::Sequence<OUString> SAL_CALL getFileExtensions() override
    {
        return uno::Sequence<OUString>(m_aExtensions.data(),
                                       static_cast<sal_Int32>(m_aExtensions.size()));
    }
    void SAL_CALL exportProject(const uno::Reference<XGuideProject>& xProject,
                                const OUString& rOutputUrl,
                                const uno::Sequence<OUString>& rTopicIds) override
    {
        ExportProject(xProject, rOutputUrl, rTopicIds, meFormat);
    }

private:
    OUString m_aId;
    OUString m_aDisplayName;
    OUString m_aDefaultFile;
    std::vector<OUString> m_aExtensions;
    nat::ExportFormat meFormat;
};

class ExportRegistryImpl final : public cppu::WeakImplHelper<XGuideExportRegistry>
{
public:
    ExportRegistryImpl()
    {
        for (const char* pId : { "html", "html-single", "pdf", "odt", "docx", "epub", "markdown",
                                 "qch" })
        {
            const ExporterInfo* pInfo = FindExporterInfo(OUString::createFromAscii(pId));
            if (pInfo)
                registerExporter(uno::Reference<XGuideExporter>(new ExporterImpl(*pInfo)));
        }
    }

    void SAL_CALL registerExporter(const uno::Reference<XGuideExporter>& xExporter) override
    {
        if (!xExporter.is())
            return;
        const OUString aId = xExporter->getId();
        for (auto& xExisting : m_aExporters)
        {
            if (xExisting->getId() == aId)
            {
                xExisting = xExporter;
                return;
            }
        }
        m_aExporters.push_back(xExporter);
    }

    void SAL_CALL unregisterExporter(const OUString& rExporterId) override
    {
        m_aExporters.erase(
            std::remove_if(m_aExporters.begin(), m_aExporters.end(),
                           [&](const uno::Reference<XGuideExporter>& xExporter)
                           { return xExporter->getId() == rExporterId; }),
            m_aExporters.end());
    }

    uno::Sequence<uno::Reference<XGuideExporter>> SAL_CALL getExporters() override
    {
        return uno::Sequence<uno::Reference<XGuideExporter>>(
            m_aExporters.data(), static_cast<sal_Int32>(m_aExporters.size()));
    }

    uno::Reference<XGuideExporter> SAL_CALL getExporter(const OUString& rExporterId) override
    {
        for (const auto& xExporter : m_aExporters)
            if (xExporter->getId() == rExporterId)
                return xExporter;
        return {};
    }

private:
    std::vector<uno::Reference<XGuideExporter>> m_aExporters;
};

class PrinterImpl final : public cppu::WeakImplHelper<XGuidePrinter>
{
public:
    void SAL_CALL printProject(const uno::Reference<XGuideProject>& xProject,
                               const uno::Sequence<OUString>& rTopicIds) override
    {
        if (!xProject.is())
            ThrowIoError(u"Cannot print the project"_ustr);
        nat::GuideProject aProject;
        SnapshotProject(xProject, aProject);
        if (aProject.Topics().empty())
            ThrowIoError(u"The project has no topics"_ustr);
        std::vector<OUString> aSelected;
        aSelected.reserve(static_cast<size_t>(rTopicIds.getLength()));
        for (const auto& rId : rTopicIds)
            aSelected.push_back(rId);
        std::vector<const nat::GuideTopic*> aOrder;
        std::set<OUString> aIncluded;
        OUString aError;
        if (!nat::CollectExportTopics(aProject, aSelected, aOrder, aIncluded, aError))
            ThrowIoError(aError);
        const auto aBodies = RenderBodies(aProject, aOrder, nat::ExportFormat::Pdf);
        const nat::ExportContext aContext{ aProject, aOrder, aIncluded, aBodies };
        if (!nat::PrintDocument(aContext, aError))
            ThrowIoError(aError.isEmpty() ? u"Cannot print the project"_ustr : aError);
    }
};

uno::XInterface* CreateExporterById(const char* pId)
{
    const ExporterInfo* pInfo = FindExporterInfo(OUString::createFromAscii(pId));
    if (!pInfo)
        return nullptr;
    return cppu::acquire(new ExporterImpl(*pInfo));
}
}
} // namespace guideservices

#define GUIDE_EXPORTER_CTOR(name, id)                                                          \
    extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*                                      \
        com_sun_star_comp_guide_Exporter_##name##_get_implementation(                          \
            css::uno::XComponentContext*, css::uno::Sequence<css::uno::Any> const&)            \
    {                                                                                          \
        return guideservices::CreateExporterById(id);                                          \
    }

GUIDE_EXPORTER_CTOR(Html, "html")
GUIDE_EXPORTER_CTOR(HtmlSingle, "html-single")
GUIDE_EXPORTER_CTOR(Pdf, "pdf")
GUIDE_EXPORTER_CTOR(Odt, "odt")
GUIDE_EXPORTER_CTOR(Docx, "docx")
GUIDE_EXPORTER_CTOR(Epub, "epub")
GUIDE_EXPORTER_CTOR(Markdown, "markdown")
GUIDE_EXPORTER_CTOR(Qch, "qch")

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_ExportRegistry_get_implementation(css::uno::XComponentContext*,
                                                          css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::ExportRegistryImpl());
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_Printer_get_implementation(css::uno::XComponentContext*,
                                                   css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::PrinterImpl());
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
