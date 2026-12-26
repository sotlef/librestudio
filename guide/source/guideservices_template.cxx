/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideservices_common.hxx"

#include "guidetemplate.hxx"

#include <com/sun/star/guide/XGuideTemplateEngine.hpp>
#include <com/sun/star/guide/XGuideTemplateProvider.hpp>
#include <com/sun/star/guide/theProjectFactory.hpp>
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
class BuiltinTemplatesProvider final : public cppu::WeakImplHelper<XGuideTemplateProvider>
{
public:
    OUString SAL_CALL getId() override { return u"builtin"_ustr; }
    OUString SAL_CALL getDisplayName() override { return u"Built-in templates"_ustr; }

    uno::Sequence<GuideTopicTemplate> SAL_CALL getTemplates() override
    {
        const std::vector<nat::TopicTemplate> aTemplates = nat::BuiltinTopicTemplates();
        uno::Sequence<GuideTopicTemplate> aResult(static_cast<sal_Int32>(aTemplates.size()));
        GuideTopicTemplate* pResult = aResult.getArray();
        for (sal_Int32 i = 0; i < aResult.getLength(); ++i)
        {
            const nat::TopicTemplate& rTemplate = aTemplates[static_cast<size_t>(i)];
            pResult[i].Id = rTemplate.aId;
            pResult[i].Name = rTemplate.aName;
            pResult[i].Title = rTemplate.aTitle;
            pResult[i].Content = MarkdownToBlocks(rTemplate.aContent);
        }
        return aResult;
    }
};

class TemplateEngineImpl final : public cppu::WeakImplHelper<XGuideTemplateEngine>
{
public:
    explicit TemplateEngineImpl(uno::Reference<uno::XComponentContext> xContext)
        : m_xContext(std::move(xContext))
    {
        registerProvider(uno::Reference<XGuideTemplateProvider>(new BuiltinTemplatesProvider()));
    }

    void SAL_CALL registerProvider(const uno::Reference<XGuideTemplateProvider>& xProvider) override
    {
        if (!xProvider.is())
            return;
        const OUString aId = xProvider->getId();
        for (auto& xExisting : m_aProviders)
        {
            if (xExisting->getId() == aId)
            {
                xExisting = xProvider;
                return;
            }
        }
        m_aProviders.push_back(xProvider);
    }

    void SAL_CALL unregisterProvider(const OUString& rProviderId) override
    {
        m_aProviders.erase(
            std::remove_if(m_aProviders.begin(), m_aProviders.end(),
                           [&](const uno::Reference<XGuideTemplateProvider>& xProvider)
                           { return xProvider->getId() == rProviderId; }),
            m_aProviders.end());
    }

    uno::Sequence<uno::Reference<XGuideTemplateProvider>> SAL_CALL getProviders() override
    {
        return uno::Sequence<uno::Reference<XGuideTemplateProvider>>(
            m_aProviders.data(), static_cast<sal_Int32>(m_aProviders.size()));
    }

    uno::Sequence<GuideTopicTemplate> SAL_CALL getTemplates() override
    {
        std::vector<GuideTopicTemplate> aTemplates;
        for (const auto& xProvider : m_aProviders)
        {
            const auto aProvided = xProvider->getTemplates();
            for (const auto& rTemplate : aProvided)
            {
                bool bDuplicate = false;
                for (const auto& rExisting : aTemplates)
                {
                    if (rExisting.Id == rTemplate.Id)
                    {
                        bDuplicate = true;
                        break;
                    }
                }
                if (!bDuplicate)
                    aTemplates.push_back(rTemplate);
            }
        }
        return uno::Sequence<GuideTopicTemplate>(
            aTemplates.data(), static_cast<sal_Int32>(aTemplates.size()));
    }

    uno::Reference<XGuideContent> SAL_CALL renderContent(
        const uno::Reference<XGuideContent>& xContent,
        const uno::Reference<XGuideProject>& xProject,
        const uno::Reference<XGuideTopic>& xTopic) override
    {
        nat::GuideTopic aTopic;
        if (xTopic.is())
        {
            aTopic.aId = xTopic->getId();
            aTopic.aTitle = xTopic->getTitle();
            aTopic.aParent = xTopic->getParentId();
            aTopic.aKeywords = xTopic->getKeywords();
            aTopic.aDescription = xTopic->getDescription();
            aTopic.eStatus = TopicStatusFromUno(xTopic->getStatus());
            aTopic.bExcluded = xTopic->isExcluded();
        }
        return Render(xContent, xProject, aTopic);
    }

    uno::Reference<XGuideContent> SAL_CALL renderContentForTitle(
        const uno::Reference<XGuideContent>& xContent,
        const uno::Reference<XGuideProject>& xProject, const OUString& rTopicTitle) override
    {
        nat::GuideTopic aTopic;
        aTopic.aId = u"preview"_ustr;
        aTopic.aTitle = rTopicTitle.trim().isEmpty() ? u"Topic"_ustr : rTopicTitle.trim();
        return Render(xContent, xProject, aTopic);
    }

private:
    uno::Reference<XGuideContent> Render(const uno::Reference<XGuideContent>& xContent,
                                         const uno::Reference<XGuideProject>& xProject,
                                         const nat::GuideTopic& rTopic)
    {
        const uno::Reference<XGuideProjectFactory> xFactory = theProjectFactory::get(m_xContext);
        if (!xFactory.is() || !xContent.is() || !xProject.is())
            return xFactory.is() ? xFactory->createContent({}) : uno::Reference<XGuideContent>();
        const OUString aMarkdown = BlocksToMarkdown(xContent->getBlocks());
        nat::GuideProject aProject;
        aProject.Settings() = SettingsFromUno(xProject->getSettings());
        aProject.SetUrl(xProject->getUrl());
        const OUString aExpanded = nat::ExpandTemplateText(aMarkdown, aProject, rTopic);
        return xFactory->createContent(MarkdownToBlocks(aExpanded));
    }

    uno::Reference<uno::XComponentContext> m_xContext;
    std::vector<uno::Reference<XGuideTemplateProvider>> m_aProviders;
};
}
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_BuiltinTemplates_get_implementation(css::uno::XComponentContext*,
                                                            css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::BuiltinTemplatesProvider());
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_TemplateEngine_get_implementation(css::uno::XComponentContext* pContext,
                                                          css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::TemplateEngineImpl(
        uno::Reference<uno::XComponentContext>(pContext)));
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
