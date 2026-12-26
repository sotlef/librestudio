/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guidesidebar.hxx"

#include "guidepanel.hxx"
#include "guideviewshell.hxx"

#include <com/sun/star/awt/XWindow.hpp>
#include <com/sun/star/beans/PropertyValue.hpp>
#include <com/sun/star/container/XSet.hpp>
#include <com/sun/star/frame/XFrame.hpp>
#include <com/sun/star/lang/XServiceInfo.hpp>
#include <com/sun/star/lang/XSingleComponentFactory.hpp>
#include <com/sun/star/ui/LayoutSize.hpp>
#include <com/sun/star/ui/XUIElement.hpp>
#include <com/sun/star/ui/XUIElementFactory.hpp>
#include <com/sun/star/uno/Any.hxx>
#include <com/sun/star/uno/XComponentContext.hpp>
#include <comphelper/compbase.hxx>
#include <comphelper/namedvaluecollection.hxx>
#include <cppuhelper/factory.hxx>
#include <cppuhelper/supportsservice.hxx>
#include <cppuhelper/weak.hxx>
#include <sal/log.hxx>
#include <sfx2/sidebar/PanelLayout.hxx>
#include <sfx2/sidebar/SidebarPanelBase.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/TransportAsXWindow.hxx>
#include <vcl/weld/TreeView.hxx>
#include <vcl/weld/Widget.hxx>

#include <functional>
#include <map>
#include <memory>
#include <set>

namespace guide
{
namespace
{
const OUString& FolderIcon()
{
    static const OUString aIcon(u"cmd/32/open.png"_ustr);
    return aIcon;
}

const OUString& ArticleIcon()
{
    static const OUString aIcon(u"cmd/32/showsinglepage.png"_ustr);
    return aIcon;
}

class GuideTopicsPanel final : public PanelLayout, public TopicListListener
{
public:
    explicit GuideTopicsPanel(weld::Widget* pParent)
        : PanelLayout(pParent, u"GuideTopicsPanel"_ustr, u"guide/ui/guidetopicspanel.ui"_ustr)
        , m_xTree(m_xBuilder->weld_tree_view(u"topic_tree"_ustr))
    {
        m_xTree->connect_selection_changed(LINK(this, GuideTopicsPanel, SelectionChangedHdl));
        m_xTree->set_column_fixed_widths({ 230 });
        if (GuidePanel* pPanel = GetGuidePanel())
        {
            pPanel->SetTopicListListener(this);
            Rebuild();
        }
    }

    ~GuideTopicsPanel() override
    {
        if (GuidePanel* pPanel = GetGuidePanel())
            pPanel->ClearTopicListListener(this);
    }

    void TopicListChanged() override { Rebuild(); }

    void CurrentTopicChanged(const OUString& rId) override
    {
        SelectCurrent(rId);
        if (auto it = m_aIters.find(rId); it != m_aIters.end())
            m_xTree->scroll_to_row(*it->second);
    }

    void TopicTitleChanged(const OUString& rId, const OUString& rTitle) override
    {
        if (auto it = m_aIters.find(rId); it != m_aIters.end())
            m_xTree->set_text(*it->second, rTitle, 0);
    }

private:
    GuidePanel* GetGuidePanel() const
    {
        Shell* pShell = Shell::Current();
        return pShell ? &pShell->Panel() : nullptr;
    }

    void Rebuild()
    {
        m_bSyncing = true;
        m_xTree->freeze();
        m_xTree->clear();
        m_aIters.clear();

        GuidePanel* pPanel = GetGuidePanel();
        if (pPanel)
        {
            const auto& rTopics = pPanel->Topics();
            std::set<OUString> aKnown;
            for (const GuideTopic& rTopic : rTopics)
                aKnown.insert(rTopic.aId);
            std::set<OUString> aParents;
            for (const GuideTopic& rTopic : rTopics)
                if (aKnown.count(rTopic.aParent))
                    aParents.insert(rTopic.aParent);
            std::set<OUString> aAdded;
            std::vector<OUString> aExpandOrder;

            std::function<void(const OUString&, const weld::TreeIter*)> addLevel
                = [&](const OUString& rParent, const weld::TreeIter* pParent)
            {
                for (const GuideTopic& rTopic : rTopics)
                {
                    if (aAdded.count(rTopic.aId))
                        continue;
                    const OUString aParent
                        = aKnown.count(rTopic.aParent) ? rTopic.aParent : OUString();
                    if (aParent != rParent)
                        continue;
                    std::unique_ptr<weld::TreeIter> xIter = m_xTree->make_iterator();
                    m_xTree->insert(pParent, -1, &rTopic.aTitle, &rTopic.aId, nullptr, nullptr,
                                    false, xIter.get());
                    m_xTree->set_image(*xIter, aParents.count(rTopic.aId) ? FolderIcon()
                                                                         : ArticleIcon());
                    m_xTree->set_text_emphasis(*xIter, false, 0);
                    m_aIters[rTopic.aId] = std::move(xIter);
                    aExpandOrder.push_back(rTopic.aId);
                    aAdded.insert(rTopic.aId);
                    addLevel(rTopic.aId, m_aIters[rTopic.aId].get());
                }
            };
            addLevel(OUString(), nullptr);

            m_xTree->thaw();
            for (const OUString& rId : aExpandOrder)
                m_xTree->expand_row(*m_aIters[rId]);
        }
        else
            m_xTree->thaw();

        if (pPanel)
            SelectCurrent(pPanel->CurrentTopicId());
        m_bSyncing = false;
    }

    void SelectCurrent(const OUString& rId)
    {
        const bool bWasSyncing = m_bSyncing;
        m_bSyncing = true;
        m_xTree->unselect_all();
        if (auto it = m_aIters.find(rId); it != m_aIters.end())
            m_xTree->select(*it->second);
        m_bSyncing = bWasSyncing;
    }

    DECL_LINK(SelectionChangedHdl, weld::ItemView&, void);

    std::unique_ptr<weld::TreeView> m_xTree;
    std::map<OUString, std::unique_ptr<weld::TreeIter>> m_aIters;
    bool m_bSyncing = false;
};

IMPL_LINK_NOARG(GuideTopicsPanel, SelectionChangedHdl, weld::ItemView&, void)
{
    if (m_bSyncing)
        return;
    const OUString aId = m_xTree->get_selected_id();
    if (aId.isEmpty())
        return;
    if (GuidePanel* pPanel = GetGuidePanel())
        pPanel->SelectTopic(aId);
}

class PanelFactory final
    : public comphelper::WeakComponentImplHelper<css::ui::XUIElementFactory, css::lang::XServiceInfo>
{
public:
    css::uno::Reference<css::ui::XUIElement> SAL_CALL createUIElement(
        const OUString& rsResourceURL,
        const css::uno::Sequence<css::beans::PropertyValue>& rArguments) override
    {
        const comphelper::NamedValueCollection aArguments(rArguments);
        css::uno::Reference<css::frame::XFrame> xFrame(sfx2::sidebar::GetFrame(aArguments));
        css::uno::Reference<css::awt::XWindow> xParentWindow(
            aArguments.getOrDefault(u"ParentWindow"_ustr,
                                    css::uno::Reference<css::awt::XWindow>()));
        weld::Widget* pParent = nullptr;
        if (auto* pTunnel = dynamic_cast<weld::TransportAsXWindow*>(xParentWindow.get()))
            pParent = pTunnel->getWidget();
        if (!pParent || !xFrame.is() || !rsResourceURL.endsWith("/GuideTopicsPanel"))
            return {};
        css::ui::LayoutSize aLayoutSize(0, -1, -1);
        auto xControl = std::make_unique<GuideTopicsPanel>(pParent);
        return sfx2::sidebar::SidebarPanelBase::Create(rsResourceURL, xFrame, std::move(xControl),
                                                       aLayoutSize);
    }

    OUString SAL_CALL getImplementationName() override
    {
        return u"com.sun.star.comp.guide.sidebar.PanelFactory"_ustr;
    }

    sal_Bool SAL_CALL supportsService(const OUString& rServiceName) override
    {
        return cppu::supportsService(this, rServiceName);
    }

    css::uno::Sequence<OUString> SAL_CALL getSupportedServiceNames() override
    {
        return { u"com.sun.star.ui.UIElementFactory"_ustr };
    }
};

css::uno::Reference<css::uno::XInterface> SAL_CALL CreatePanelFactory(
    const css::uno::Reference<css::uno::XComponentContext>&)
{
    return static_cast<cppu::OWeakObject*>(new PanelFactory());
}
}

void RegisterGuidePanelFactory(
    const css::uno::Reference<css::uno::XComponentContext>& rContext)
{
    try
    {
        css::uno::Reference<css::lang::XSingleComponentFactory> xFactory
            = cppu::createSingleComponentFactory(
                CreatePanelFactory, u"com.sun.star.comp.guide.sidebar.PanelFactory"_ustr,
                { u"com.sun.star.ui.UIElementFactory"_ustr });
        css::uno::Reference<css::lang::XServiceInfo> xInfo(xFactory, css::uno::UNO_QUERY_THROW);
        css::uno::Reference<css::container::XSet> xSet(
            rContext->getServiceManager(), css::uno::UNO_QUERY_THROW);
        xSet->insert(css::uno::Any(xInfo));
    }
    catch (const css::uno::Exception& rException)
    {
        SAL_WARN("guide", "cannot register the sidebar panel factory: " << rException.Message);
    }
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
