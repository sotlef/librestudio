/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideservices_common.hxx"

#include "guideimport.hxx"

#include <com/sun/star/guide/XGuideImportRegistry.hpp>
#include <com/sun/star/guide/XGuideImporter.hpp>
#include <com/sun/star/io/IOException.hpp>
#include <cppuhelper/implbase.hxx>
#include <com/sun/star/uno/XComponentContext.hpp>

#include <algorithm>
#include <utility>
#include <vector>

using namespace css;
using namespace css::guide;
namespace nat = ::guide;

namespace guideservices
{
namespace
{
void ThrowIoError(const OUString& rMessage)
{
    io::IOException aException;
    aException.Message = rMessage;
    throw aException;
}

class ImporterImpl final : public cppu::WeakImplHelper<XGuideImporter>
{
public:
    OUString SAL_CALL getId() override { return u"documents"_ustr; }
    OUString SAL_CALL getDisplayName() override { return u"Documents"_ustr; }
    uno::Sequence<OUString> SAL_CALL getFileExtensions() override
    {
        return { u"md"_ustr, u"markdown"_ustr, u"txt"_ustr, u"html"_ustr, u"htm"_ustr,
                 u"xhtml"_ustr, u"docx"_ustr, u"odt"_ustr };
    }

    sal_Bool SAL_CALL canImport(const OUString& rUrl) override
    {
        const OUString aExt = LowercaseExtension(rUrl);
        for (const auto& rCandidate : getFileExtensions())
            if (rCandidate == aExt)
                return true;
        return false;
    }

    OUString SAL_CALL importIntoProject(const uno::Reference<XGuideProject>& xProject,
                                        const OUString& rInputUrl, sal_Int32 nSplitLevel,
                                        sal_Bool bReplaceExisting) override
    {
        if (!xProject.is())
            ThrowIoError(u"Cannot import into the project"_ustr);
        std::vector<nat::ImportedTopic> aTopics;
        std::vector<nat::ImportedAsset> aAssets;
        OUString aError;
        if (!nat::ImportTopicsFromFile(rInputUrl, static_cast<int>(nSplitLevel), aTopics,
                                         aAssets, aError))
            ThrowIoError(aError.isEmpty() ? u"Cannot import the document"_ustr : aError);
        if (aTopics.empty())
            ThrowIoError(u"No topics were imported"_ustr);

        if (bReplaceExisting)
        {
            const auto aExisting = xProject->getTopics();
            for (const auto& xTopic : aExisting)
            {
                if (!xTopic.is())
                    continue;
                if (xProject->getTopic(xTopic->getId()).is())
                    xProject->removeTopic(xTopic->getId());
            }
        }

        std::vector<std::pair<OUString, OUString>> aAssetMap;
        for (const nat::ImportedAsset& rAsset : aAssets)
        {
            const OUString aAssetPath
                = xProject->addAsset(BytesToSequence(rAsset.aBytes), rAsset.aSource);
            if (!aAssetPath.isEmpty())
                aAssetMap.emplace_back(rAsset.aSource, aAssetPath);
        }

        OUString aFirstId;
        for (const nat::ImportedTopic& rImported : aTopics)
        {
            OUString aContent = rImported.aContent;
            for (const auto& [rSource, rAssetPath] : aAssetMap)
            {
                const OUString aFromLink = u"]("_ustr + rSource + u")"_ustr;
                const OUString aToLink = u"]("_ustr + rAssetPath + u")"_ustr;
                aContent = aContent.replaceAll(aFromLink, aToLink);
                const OUString aFromSrc = u"src=\""_ustr + rSource + u"\""_ustr;
                const OUString aToSrc = u"src=\""_ustr + rAssetPath + u"\""_ustr;
                aContent = aContent.replaceAll(aFromSrc, aToSrc);
            }
            const OUString aTitle = rImported.aTitle.trim().isEmpty()
                                        ? u"Imported"_ustr
                                        : rImported.aTitle.trim();
            const uno::Reference<XGuideTopic> xTopic
                = xProject->createTopic(aTitle, OUString(), MarkdownToBlocks(aContent));
            if (aFirstId.isEmpty() && xTopic.is())
                aFirstId = xTopic->getId();
        }
        return aFirstId;
    }
};

class ImportRegistryImpl final : public cppu::WeakImplHelper<XGuideImportRegistry>
{
public:
    ImportRegistryImpl()
    {
        registerImporter(uno::Reference<XGuideImporter>(new ImporterImpl()));
    }

    void SAL_CALL registerImporter(const uno::Reference<XGuideImporter>& xImporter) override
    {
        if (!xImporter.is())
            return;
        const OUString aId = xImporter->getId();
        for (auto& xExisting : m_aImporters)
        {
            if (xExisting->getId() == aId)
            {
                xExisting = xImporter;
                return;
            }
        }
        m_aImporters.push_back(xImporter);
    }

    void SAL_CALL unregisterImporter(const OUString& rImporterId) override
    {
        m_aImporters.erase(
            std::remove_if(m_aImporters.begin(), m_aImporters.end(),
                           [&](const uno::Reference<XGuideImporter>& xImporter)
                           { return xImporter->getId() == rImporterId; }),
            m_aImporters.end());
    }

    uno::Sequence<uno::Reference<XGuideImporter>> SAL_CALL getImporters() override
    {
        return uno::Sequence<uno::Reference<XGuideImporter>>(
            m_aImporters.data(), static_cast<sal_Int32>(m_aImporters.size()));
    }

    uno::Reference<XGuideImporter> SAL_CALL findImporter(const OUString& rUrl) override
    {
        for (const auto& xImporter : m_aImporters)
        {
            try
            {
                if (xImporter->canImport(rUrl))
                    return xImporter;
            }
            catch (const uno::Exception&)
            {
            }
        }
        return {};
    }

private:
    std::vector<uno::Reference<XGuideImporter>> m_aImporters;
};
}
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_DocumentImporter_get_implementation(css::uno::XComponentContext*,
                                                            css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::ImporterImpl());
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_ImportRegistry_get_implementation(css::uno::XComponentContext*,
                                                          css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::ImportRegistryImpl());
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
