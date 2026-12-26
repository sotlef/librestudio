/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "common.hxx"

#include "../template.hxx"

#include <com/sun/star/guide/XTemplateEngine.hpp>
#include <com/sun/star/guide/XTemplateProvider.hpp>
#include <com/sun/star/guide/theProjectFactory.hpp>
#include <cppuhelper/implbase.hxx>
#include <com/sun/star/uno/XComponentContext.hpp>

#include <algorithm>
#include <utility>
#include <vector>

using namespace css;
using namespace css::guide;
namespace nat = ::guide;

namespace guide::services
{
namespace
{
class BuiltinTemplatesProvider final : public cppu::WeakImplHelper<XTemplateProvider>
{
public:
    OUString SAL_CALL getId() override { return u"builtin"_ustr; }
    OUString SAL_CALL getDisplayName() override { return u"Built-in templates"_ustr; }

    uno::Sequence<css::guide::TopicTemplate> SAL_CALL getTemplates() override
    {
        const std::vector<nat::TopicTemplate> aTemplates = nat::BuiltinTopicTemplates();
        uno::Sequence<css::guide::TopicTemplate> aResult(static_cast<sal_Int32>(aTemplates.size()));
        css::guide::TopicTemplate* pResult = aResult.getArray();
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

class TemplateEngineImpl final : public cppu::WeakImplHelper<XTemplateEngine>
{
public:
    explicit TemplateEngineImpl(uno::Reference<uno::XComponentContext> xContext)
        : m_xContext(std::move(xContext))
    {
        registerProvider(uno::Reference<XTemplateProvider>(new BuiltinTemplatesProvider()));
    }

    void SAL_CALL registerProvider(const uno::Reference<XTemplateProvider>& xProvider) override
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
                           [&](const uno::Reference<XTemplateProvider>& xProvider)
                           { return xProvider->getId() == rProviderId; }),
            m_aProviders.end());
    }

    uno::Sequence<uno::Reference<XTemplateProvider>> SAL_CALL getProviders() override
    {
        return uno::Sequence<uno::Reference<XTemplateProvider>>(
            m_aProviders.data(), static_cast<sal_Int32>(m_aProviders.size()));
    }

    uno::Sequence<css::guide::TopicTemplate> SAL_CALL getTemplates() override
    {
        std::vector<css::guide::TopicTemplate> aTemplates;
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
        return uno::Sequence<css::guide::TopicTemplate>(
            aTemplates.data(), static_cast<sal_Int32>(aTemplates.size()));
    }

    uno::Reference<XContent> SAL_CALL renderContent(
        const uno::Reference<XContent>& xContent,
        const uno::Reference<XProject>& xProject,
        const uno::Reference<XTopic>& xTopic) override
    {
        nat::Topic aTopic;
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

    uno::Reference<XContent> SAL_CALL renderContentForTitle(
        const uno::Reference<XContent>& xContent,
        const uno::Reference<XProject>& xProject, const OUString& rTopicTitle) override
    {
        nat::Topic aTopic;
        aTopic.aId = u"preview"_ustr;
        aTopic.aTitle = rTopicTitle.trim().isEmpty() ? u"Topic"_ustr : rTopicTitle.trim();
        return Render(xContent, xProject, aTopic);
    }

private:
    uno::Reference<XContent> Render(const uno::Reference<XContent>& xContent,
                                         const uno::Reference<XProject>& xProject,
                                         const nat::Topic& rTopic)
    {
        const uno::Reference<XProjectFactory> xFactory = theProjectFactory::get(m_xContext);
        if (!xFactory.is() || !xContent.is() || !xProject.is())
            return xFactory.is() ? xFactory->createContent({}) : uno::Reference<XContent>();
        const OUString aMarkdown = BlocksToMarkdown(xContent->getBlocks());
        nat::Project aProject;
        aProject.Settings() = SettingsFromUno(xProject->getSettings());
        aProject.SetUrl(xProject->getUrl());
        const OUString aExpanded = nat::ExpandTemplateText(aMarkdown, aProject, rTopic);
        return xFactory->createContent(MarkdownToBlocks(aExpanded));
    }

    uno::Reference<uno::XComponentContext> m_xContext;
    std::vector<uno::Reference<XTemplateProvider>> m_aProviders;
};
}
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_BuiltinTemplates_get_implementation(css::uno::XComponentContext*,
                                                            css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new ::guide::services::BuiltinTemplatesProvider());
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_TemplateEngine_get_implementation(css::uno::XComponentContext* pContext,
                                                          css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new ::guide::services::TemplateEngineImpl(
        uno::Reference<uno::XComponentContext>(pContext)));
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
