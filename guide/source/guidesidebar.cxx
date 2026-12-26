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
#include <tools/gen.hxx>
#include <vcl/commandevent.hxx>
#include <vcl/transfer.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Entry.hxx>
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

class TopicsDropTarget;

class GuideTopicsPanel final : public PanelLayout, public TopicListListener
{
public:
    explicit GuideTopicsPanel(weld::Widget* pParent)
        : PanelLayout(pParent, u"GuideTopicsPanel"_ustr, u"guide/ui/guidetopicspanel.ui"_ustr)
        , m_xFilter(m_xBuilder->weld_entry(u"topic_filter"_ustr))
        , m_xTree(m_xBuilder->weld_tree_view(u"topic_tree"_ustr))
    {
        m_xFilter->set_placeholder_text(u"Filter topics"_ustr);
        m_xFilter->connect_changed(LINK(this, GuideTopicsPanel, FilterChangedHdl));
        m_xFilter->connect_activate(LINK(this, GuideTopicsPanel, FilterActivateHdl));
        m_xTree->connect_selection_changed(LINK(this, GuideTopicsPanel, SelectionChangedHdl));
        m_xTree->connect_command(LINK(this, GuideTopicsPanel, CommandHdl));
        m_xTree->connect_drag_begin(LINK(this, GuideTopicsPanel, DragBeginHdl));
        m_xTree->set_column_fixed_widths({ 230 });
        m_xDragHelper.set(new TransferDataContainer);
        m_xDragHelper->CopyString(u"guide-topic"_ustr);
        m_xTree->enable_drag_source(m_xDragHelper, DND_ACTION_MOVE);
        m_xDropTarget = std::make_unique<TopicsDropTarget>(*this, *m_xTree);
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
        if (m_bSelectingFromTree)
            return;
        auto it = m_aIters.find(rId);
        if (it == m_aIters.end())
            return;
        bool bVisible = false;
        m_xTree->visible_foreach(
            [&](weld::TreeIter& rVisible)
            {
                if (m_xTree->get_id(rVisible) == rId)
                {
                    bVisible = true;
                    return true;
                }
                return false;
            });
        if (!bVisible)
            m_xTree->scroll_to_row(*it->second);
    }

    void TopicTitleChanged(const OUString& rId, const OUString& rTitle) override
    {
        if (!m_sFilter.isEmpty())
        {
            Rebuild();
            return;
        }
        if (auto it = m_aIters.find(rId); it != m_aIters.end())
            m_xTree->set_text(*it->second, rTitle, 0);
    }

private:
    friend class TopicsDropTarget;

    GuidePanel* GetGuidePanel() const
    {
        Shell* pShell = Shell::Current();
        return pShell ? &pShell->Panel() : nullptr;
    }

    bool MatchFilter(const GuideTopic& rTopic) const
    {
        if (m_sFilter.isEmpty())
            return true;
        const OUString aText = rTopic.aTitle + u" "_ustr + rTopic.aKeywords;
        return aText.toAsciiLowerCase().indexOf(m_sFilter) >= 0;
    }

    void Rebuild()
    {
        m_sFilter = m_xFilter ? m_xFilter->get_text().trim().toAsciiLowerCase() : OUString();
        m_bSyncing = true;
        m_xTree->freeze();
        m_xTree->clear();
        m_aIters.clear();

        GuidePanel* pPanel = GetGuidePanel();
        if (pPanel)
        {
            const auto& rTopics = pPanel->Topics();
            std::set<OUString> aKnown;
            std::map<OUString, const GuideTopic*> aById;
            for (const GuideTopic& rTopic : rTopics)
            {
                aKnown.insert(rTopic.aId);
                aById[rTopic.aId] = &rTopic;
            }
            std::set<OUString> aVisible;
            if (m_sFilter.isEmpty())
                aVisible = aKnown;
            else
            {
                for (const GuideTopic& rTopic : rTopics)
                {
                    if (!MatchFilter(rTopic))
                        continue;
                    OUString aCurrent = rTopic.aId;
                    std::set<OUString> aSeen;
                    while (!aCurrent.isEmpty() && aSeen.insert(aCurrent).second)
                    {
                        aVisible.insert(aCurrent);
                        auto it = aById.find(aCurrent);
                        if (it == aById.end())
                            break;
                        aCurrent = aKnown.count(it->second->aParent)
                                       ? it->second->aParent
                                       : OUString();
                    }
                }
            }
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
                    if (aAdded.count(rTopic.aId) || !aVisible.count(rTopic.aId))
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

    bool ResolveDrop(const Point& rPos, OUString& rSourceId, OUString& rTargetId, bool& rInto,
                     bool& rAfter) const
    {
        rSourceId = m_xTree->get_selected_id();
        rTargetId.clear();
        rInto = false;
        rAfter = false;
        if (rSourceId.isEmpty() || !m_sFilter.isEmpty())
            return false;
        std::unique_ptr<weld::TreeIter> xTarget = m_xTree->get_dest_row_at_pos(rPos, false, false);
        if (!xTarget)
            return true;
        rTargetId = m_xTree->get_id(*xTarget);
        const tools::Rectangle aArea = m_xTree->get_row_area(*xTarget);
        const tools::Long nHeight = aArea.GetHeight();
        if (nHeight > 0)
        {
            if (rPos.Y() >= aArea.Top() + nHeight / 4 && rPos.Y() <= aArea.Bottom() - nHeight / 4)
                rInto = true;
            else if (rPos.Y() > aArea.Bottom() - nHeight / 4)
                rAfter = true;
        }
        return true;
    }

    bool CanDropAt(const Point& rPos) const
    {
        GuidePanel* pPanel = GetGuidePanel();
        if (!pPanel)
            return false;
        OUString aSource;
        OUString aTarget;
        bool bInto = false;
        bool bAfter = false;
        if (!ResolveDrop(rPos, aSource, aTarget, bInto, bAfter))
            return false;
        return pPanel->CanMoveTopicRelative(aSource, aTarget, bInto, bAfter);
    }

    void DropAt(const Point& rPos)
    {
        GuidePanel* pPanel = GetGuidePanel();
        if (!pPanel)
            return;
        OUString aSource;
        OUString aTarget;
        bool bInto = false;
        bool bAfter = false;
        if (ResolveDrop(rPos, aSource, aTarget, bInto, bAfter))
            pPanel->MoveTopicRelative(aSource, aTarget, bInto, bAfter);
    }

    DECL_LINK(FilterChangedHdl, weld::TextWidget&, void);
    DECL_LINK(FilterActivateHdl, weld::Entry&, bool);
    DECL_LINK(DragBeginHdl, bool&, bool);
    DECL_LINK(SelectionChangedHdl, weld::ItemView&, void);
    DECL_LINK(CommandHdl, const CommandEvent&, bool);

    std::unique_ptr<weld::Entry> m_xFilter;
    std::unique_ptr<weld::TreeView> m_xTree;
    std::map<OUString, std::unique_ptr<weld::TreeIter>> m_aIters;
    rtl::Reference<TransferDataContainer> m_xDragHelper;
    std::unique_ptr<TopicsDropTarget> m_xDropTarget;
    bool m_bSyncing = false;
    bool m_bSelectingFromTree = false;
    OUString m_sFilter;
};

IMPL_LINK_NOARG(GuideTopicsPanel, FilterChangedHdl, weld::TextWidget&, void)
{
    Rebuild();
}

IMPL_LINK_NOARG(GuideTopicsPanel, FilterActivateHdl, weld::Entry&, bool)
{
    std::unique_ptr<weld::TreeIter> xFirst = m_xTree->make_iterator();
    if (m_xTree->get_iter_first(*xFirst))
    {
        if (GuidePanel* pPanel = GetGuidePanel())
        {
            pPanel->SelectTopic(m_xTree->get_id(*xFirst));
            pPanel->FocusEditor();
        }
    }
    return true;
}

IMPL_LINK_NOARG(GuideTopicsPanel, DragBeginHdl, bool&, bool)
{
    return !m_sFilter.isEmpty();
}

IMPL_LINK_NOARG(GuideTopicsPanel, SelectionChangedHdl, weld::ItemView&, void)
{
    if (m_bSyncing)
        return;
    const OUString aId = m_xTree->get_selected_id();
    if (aId.isEmpty())
        return;
    if (GuidePanel* pPanel = GetGuidePanel())
    {
        m_bSelectingFromTree = true;
        pPanel->SelectTopic(aId);
        m_bSelectingFromTree = false;
    }
}

IMPL_LINK(GuideTopicsPanel, CommandHdl, const CommandEvent&, rEvent, bool)
{
    if (rEvent.GetCommand() != CommandEventId::ContextMenu)
        return false;
    std::unique_ptr<weld::TreeIter> xRow = rEvent.IsMouseEvent()
                                               ? m_xTree->get_dest_row_at_pos(
                                                     rEvent.GetMousePosPixel(), false, false)
                                               : m_xTree->get_cursor();
    if (!xRow)
        return false;
    const OUString aId = m_xTree->get_id(*xRow);
    if (aId.isEmpty())
        return false;
    m_xTree->select(*xRow);
    const tools::Rectangle aArea = rEvent.IsMouseEvent()
                                       ? tools::Rectangle(rEvent.GetMousePosPixel(), Size(1, 1))
                                       : m_xTree->get_row_area(*xRow);
    Shell* pShell = Shell::Current();
    if (!pShell)
        return false;
    pShell->ShowTopicContextMenu(*m_xTree, aArea, aId);
    return true;
}

class TopicsDropTarget final : public DropTargetHelper
{
public:
    TopicsDropTarget(GuideTopicsPanel& rPanel, weld::TreeView& rTree)
        : DropTargetHelper(rTree.get_drop_target())
        , m_rPanel(rPanel)
        , m_rTree(rTree)
    {
    }

    sal_Int8 AcceptDrop(const AcceptDropEvent& rEvt) override
    {
        weld::TreeView* pSource = m_rTree.get_drag_source();
        if (!pSource || pSource != &m_rTree)
            return DND_ACTION_NONE;
        m_rTree.get_dest_row_at_pos(rEvt.maPosPixel, false, true);
        if (!m_rPanel.CanDropAt(rEvt.maPosPixel))
            return DND_ACTION_NONE;
        return DND_ACTION_MOVE;
    }

    sal_Int8 ExecuteDrop(const ExecuteDropEvent& rEvt) override
    {
        weld::TreeView* pSource = m_rTree.get_drag_source();
        if (!pSource || pSource != &m_rTree)
            return DND_ACTION_NONE;
        m_rPanel.DropAt(rEvt.maPosPixel);
        return DND_ACTION_NONE;
    }

private:
    GuideTopicsPanel& m_rPanel;
    weld::TreeView& m_rTree;
};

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
