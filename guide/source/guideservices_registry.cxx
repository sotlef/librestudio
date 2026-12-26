/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include <com/sun/star/container/XContentEnumerationAccess.hpp>
#include <com/sun/star/container/XEnumeration.hpp>
#include <com/sun/star/guide/XGuidePlugin.hpp>
#include <com/sun/star/guide/XGuidePluginRegistry.hpp>
#include <com/sun/star/guide/XGuideServiceRegistry.hpp>
#include <com/sun/star/guide/theExportRegistry.hpp>
#include <com/sun/star/guide/theFormatRegistry.hpp>
#include <com/sun/star/guide/theImportRegistry.hpp>
#include <com/sun/star/guide/thePluginRegistry.hpp>
#include <com/sun/star/guide/thePrinter.hpp>
#include <com/sun/star/guide/theProjectFactory.hpp>
#include <com/sun/star/guide/theTemplateEngine.hpp>
#include <com/sun/star/lang/XServiceInfo.hpp>
#include <com/sun/star/lang/XSingleComponentFactory.hpp>
#include <com/sun/star/lang/XSingleServiceFactory.hpp>
#include <com/sun/star/uno/XComponentContext.hpp>
#include <cppuhelper/implbase.hxx>
#include <sal/log.hxx>

#include <mutex>
#include <utility>
#include <vector>

using namespace css;
using namespace css::guide;
namespace nat = ::guide;

namespace guideservices
{
namespace
{
class PluginRegistryImpl final : public cppu::WeakImplHelper<XGuidePluginRegistry>
{
public:
    explicit PluginRegistryImpl(uno::Reference<uno::XComponentContext> xContext)
        : m_xContext(std::move(xContext))
    {
    }

    void SAL_CALL activatePlugins() override
    {
        {
            std::lock_guard<std::mutex> aGuard(m_aMutex);
            if (m_bActivated)
                return;
            m_bActivated = true;
        }
        uno::Reference<container::XContentEnumerationAccess> xAccess(
            m_xContext->getServiceManager(), uno::UNO_QUERY_THROW);
        uno::Reference<container::XEnumeration> xEnum
            = xAccess->createContentEnumeration(u"com.sun.star.guide.Plugin"_ustr);
        if (!xEnum.is())
            return;
        while (xEnum->hasMoreElements())
        {
            uno::Reference<uno::XInterface> xFactory;
            xEnum->nextElement() >>= xFactory;
            try
            {
                uno::Reference<uno::XInterface> xInstance;
                if (uno::Reference<lang::XSingleComponentFactory> xCtx{ xFactory,
                                                                        uno::UNO_QUERY })
                    xInstance = xCtx->createInstanceWithContext(m_xContext);
                else if (uno::Reference<lang::XSingleServiceFactory> xSvc{ xFactory,
                                                                           uno::UNO_QUERY })
                    xInstance = xSvc->createInstance();
                uno::Reference<XGuidePlugin> xPlugin(xInstance, uno::UNO_QUERY);
                if (!xPlugin.is())
                    continue;
                xPlugin->activate();
                uno::Reference<lang::XServiceInfo> xInfo(xInstance, uno::UNO_QUERY);
                const OUString aId = xInfo.is() ? xInfo->getImplementationName()
                                                : u"plugin-"_ustr
                                                      + OUString::number(m_aPlugins.size() + 1);
                std::lock_guard<std::mutex> aGuard(m_aMutex);
                m_aPlugins.push_back(xPlugin);
                m_aPluginIds.push_back(aId);
            }
            catch (const uno::Exception& rException)
            {
                SAL_WARN("guide.services",
                         "activating a Guide plugin failed: " << rException.Message);
            }
        }
    }

    uno::Sequence<OUString> SAL_CALL getActivePluginIds() override
    {
        std::lock_guard<std::mutex> aGuard(m_aMutex);
        return uno::Sequence<OUString>(m_aPluginIds.data(),
                                       static_cast<sal_Int32>(m_aPluginIds.size()));
    }

private:
    uno::Reference<uno::XComponentContext> m_xContext;
    std::mutex m_aMutex;
    bool m_bActivated = false;
    std::vector<uno::Reference<XGuidePlugin>> m_aPlugins;
    std::vector<OUString> m_aPluginIds;
};

class ServiceRegistryImpl final : public cppu::WeakImplHelper<XGuideServiceRegistry>
{
public:
    explicit ServiceRegistryImpl(uno::Reference<uno::XComponentContext> xContext)
        : m_xContext(std::move(xContext))
    {
    }

    uno::Reference<XGuideProjectFactory> SAL_CALL getProjectFactory() override
    {
        return theProjectFactory::get(m_xContext);
    }
    uno::Reference<XGuideFormatRegistry> SAL_CALL getFormatRegistry() override
    {
        return theFormatRegistry::get(m_xContext);
    }
    uno::Reference<XGuideExportRegistry> SAL_CALL getExportRegistry() override
    {
        return theExportRegistry::get(m_xContext);
    }
    uno::Reference<XGuideImportRegistry> SAL_CALL getImportRegistry() override
    {
        return theImportRegistry::get(m_xContext);
    }
    uno::Reference<XGuideTemplateEngine> SAL_CALL getTemplateEngine() override
    {
        return theTemplateEngine::get(m_xContext);
    }
    uno::Reference<XGuidePluginRegistry> SAL_CALL getPluginRegistry() override
    {
        return thePluginRegistry::get(m_xContext);
    }
    uno::Reference<XGuidePrinter> SAL_CALL getPrinter() override
    {
        return thePrinter::get(m_xContext);
    }

private:
    uno::Reference<uno::XComponentContext> m_xContext;
};
}
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_PluginRegistry_get_implementation(
    css::uno::XComponentContext* pContext, css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::PluginRegistryImpl(
        uno::Reference<uno::XComponentContext>(pContext)));
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_ServiceRegistry_get_implementation(
    css::uno::XComponentContext* pContext, css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::ServiceRegistryImpl(
        uno::Reference<uno::XComponentContext>(pContext)));
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
