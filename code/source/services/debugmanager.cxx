/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

// theDebugManager: the debuggers, as adapters that register themselves, the
// way the version control systems do with theVcsManager, so that another
// debugger is another component and no change here.  The manager only keeps
// the list and picks from it; the sessions are made by the adapters and live
// on their own.

#include <com/sun/star/code/debug/LaunchDescriptor.hpp>
#include <com/sun/star/code/debug/Breakpoint.hpp>
#include <com/sun/star/code/debug/XBreakpointListener.hpp>
#include <com/sun/star/code/debug/XDebugAdapter.hpp>
#include <com/sun/star/code/debug/XDebugManager.hpp>
#include <com/sun/star/code/debug/XDebugManagerListener.hpp>
#include <com/sun/star/lang/IllegalArgumentException.hpp>
#include <com/sun/star/lang/XServiceInfo.hpp>
#include <com/sun/star/uno/XComponentContext.hpp>
#include <comphelper/compbase.hxx>
#include <comphelper/sequence.hxx>
#include <cppuhelper/supportsservice.hxx>
#include <sal/log.hxx>

#include <algorithm>
#include <optional>
#include <vector>

using namespace css;
using namespace css::code;
using namespace css::code::debug;

namespace codeservices
{
namespace
{
class DebugManager final
    : public comphelper::WeakComponentImplHelper<XDebugManager, lang::XServiceInfo>
{
public:
    DebugManager() = default;

    // XDebugManager
    void SAL_CALL registerAdapter(const uno::Reference<XDebugAdapter>& xAdapter) override;
    uno::Sequence<uno::Reference<XDebugAdapter>> SAL_CALL getAdapters() override;
    uno::Reference<XDebugAdapter>
        SAL_CALL findAdapter(const LaunchDescriptor& rDescriptor) override;
    void SAL_CALL requestLaunch(const LaunchDescriptor& rDescriptor) override;
    uno::Sequence<Breakpoint> SAL_CALL getBreakpoints() override;
    void SAL_CALL setBreakpoints(const uno::Sequence<Breakpoint>& rBreakpoints) override;
    void SAL_CALL toggleBreakpoint(const OUString& rUrl, sal_Int32 nLine) override;
    void SAL_CALL setExecutionPoint(const OUString& rUrl, sal_Int32 nLine) override;
    sal_Bool SAL_CALL getExecutionPoint(OUString& rUrl, sal_Int32& rLine) override;
    void SAL_CALL
    addBreakpointListener(const uno::Reference<XBreakpointListener>& xListener) override;
    void SAL_CALL
    removeBreakpointListener(const uno::Reference<XBreakpointListener>& xListener) override;
    void SAL_CALL
    addDebugManagerListener(const uno::Reference<XDebugManagerListener>& xListener) override;
    void SAL_CALL
    removeDebugManagerListener(const uno::Reference<XDebugManagerListener>& xListener) override;

    // XServiceInfo
    OUString SAL_CALL getImplementationName() override
    {
        return u"com.sun.star.comp.code.DebugManager"_ustr;
    }
    sal_Bool SAL_CALL supportsService(const OUString& rName) override
    {
        return cppu::supportsService(this, rName);
    }
    uno::Sequence<OUString> SAL_CALL getSupportedServiceNames() override { return {}; }

private:
    void disposing(std::unique_lock<std::mutex>& rGuard) override;

    std::vector<uno::Reference<XDebugAdapter>> m_aAdapters;
    std::vector<uno::Reference<XDebugManagerListener>> m_aListeners;
    std::vector<uno::Reference<XBreakpointListener>> m_aBreakpointListeners;
    std::vector<Breakpoint> m_aBreakpoints;
    OUString m_aExecutionUrl;
    sal_Int32 m_nExecutionLine = 0;

    void notifyBreakpoints(std::vector<uno::Reference<XBreakpointListener>> aListeners);
    // A request made while no one listens (the asker opens the lazily
    // created debugging UI only after asking): the next listener hears it
    // the moment it subscribes.
    std::optional<LaunchDescriptor> m_oPending;
};

void DebugManager::registerAdapter(const uno::Reference<XDebugAdapter>& xAdapter)
{
    if (!xAdapter.is())
        throw lang::IllegalArgumentException(u"null adapter"_ustr, getXWeak(), 0);
    const OUString aName = xAdapter->getName();
    std::unique_lock aGuard(m_aMutex);
    throwIfDisposed(aGuard);
    std::erase_if(m_aAdapters,
                  [&](const uno::Reference<XDebugAdapter>& x) { return x->getName() == aName; });
    m_aAdapters.push_back(xAdapter);
}

uno::Sequence<uno::Reference<XDebugAdapter>> DebugManager::getAdapters()
{
    std::unique_lock aGuard(m_aMutex);
    return comphelper::containerToSequence(m_aAdapters);
}

uno::Reference<XDebugAdapter> DebugManager::findAdapter(const LaunchDescriptor& rDescriptor)
{
    std::vector<uno::Reference<XDebugAdapter>> aAdapters;
    {
        std::unique_lock aGuard(m_aMutex);
        if (m_bDisposed)
            return {};
        aAdapters = m_aAdapters;
    }
    // asked without the lock: an adapter may well run its tool to find out
    for (const auto& xAdapter : aAdapters)
    {
        try
        {
            if (xAdapter->canDebug(rDescriptor))
                return xAdapter;
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("code.services",
                     xAdapter->getName() << " cannot tell: " << rException.Message);
        }
    }
    return {};
}

void DebugManager::requestLaunch(const LaunchDescriptor& rDescriptor)
{
    std::vector<uno::Reference<XDebugManagerListener>> aListeners;
    {
        std::unique_lock aGuard(m_aMutex);
        throwIfDisposed(aGuard);
        if (m_aListeners.empty())
        {
            // no debugging UI yet: the request waits for the first listener
            m_oPending = rDescriptor;
            return;
        }
        aListeners = m_aListeners;
    }
    // told without the lock, on the asking thread; the UI marshals
    for (const auto& xListener : aListeners)
    {
        try
        {
            xListener->launchRequested(rDescriptor);
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("code.services", "launch listener failed: " << rException.Message);
        }
    }
}

void DebugManager::addDebugManagerListener(const uno::Reference<XDebugManagerListener>& xListener)
{
    if (!xListener.is())
        throw lang::IllegalArgumentException(u"null listener"_ustr, getXWeak(), 0);
    std::optional<LaunchDescriptor> oPending;
    {
        std::unique_lock aGuard(m_aMutex);
        throwIfDisposed(aGuard);
        m_aListeners.push_back(xListener);
        oPending.swap(m_oPending);
    }
    // the waiting request, delivered on the subscribing thread
    if (oPending)
    {
        try
        {
            xListener->launchRequested(*oPending);
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("code.services", "launch listener failed: " << rException.Message);
        }
    }
}

void DebugManager::removeDebugManagerListener(
    const uno::Reference<XDebugManagerListener>& xListener)
{
    std::unique_lock aGuard(m_aMutex);
    std::erase(m_aListeners, xListener);
}

// Only what the user decided stays: a place, a condition, on or off.
static bool SameBreakpoint(const Breakpoint& rA, const Breakpoint& rB)
{
    return rA.Url == rB.Url && rA.Line == rB.Line && rA.Condition == rB.Condition
           && rA.Enabled == rB.Enabled;
}

uno::Sequence<Breakpoint> DebugManager::getBreakpoints()
{
    std::unique_lock aGuard(m_aMutex);
    return comphelper::containerToSequence(m_aBreakpoints);
}

void DebugManager::setExecutionPoint(const OUString& rUrl, sal_Int32 nLine)
{
    std::vector<uno::Reference<XBreakpointListener>> aListeners;
    {
        std::unique_lock aGuard(m_aMutex);
        throwIfDisposed(aGuard);
        const sal_Int32 nNewLine = rUrl.isEmpty() ? 0 : nLine;
        if (m_aExecutionUrl == rUrl && m_nExecutionLine == nNewLine)
            return;
        m_aExecutionUrl = rUrl;
        m_nExecutionLine = nNewLine;
        aListeners = m_aBreakpointListeners;
    }
    for (const auto& xListener : aListeners)
    {
        try
        {
            xListener->executionPointChanged();
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("code.services", "breakpoint listener failed: " << rException.Message);
        }
    }
}

sal_Bool DebugManager::getExecutionPoint(OUString& rUrl, sal_Int32& rLine)
{
    std::unique_lock aGuard(m_aMutex);
    rUrl = m_aExecutionUrl;
    rLine = m_nExecutionLine;
    return !m_aExecutionUrl.isEmpty();
}

void DebugManager::notifyBreakpoints(std::vector<uno::Reference<XBreakpointListener>> aListeners)
{
    // told without the lock, on the changing thread; the UI marshals
    for (const auto& xListener : aListeners)
    {
        try
        {
            xListener->breakpointsChanged();
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("code.services", "breakpoint listener failed: " << rException.Message);
        }
    }
}

void DebugManager::setBreakpoints(const uno::Sequence<Breakpoint>& rBreakpoints)
{
    std::vector<Breakpoint> aNew;
    for (Breakpoint aBreakpoint : rBreakpoints)
    {
        aBreakpoint.Id = 0;
        aBreakpoint.Verified = false;
        aNew.push_back(std::move(aBreakpoint));
    }
    std::vector<uno::Reference<XBreakpointListener>> aListeners;
    {
        std::unique_lock aGuard(m_aMutex);
        throwIfDisposed(aGuard);
        if (std::equal(aNew.begin(), aNew.end(), m_aBreakpoints.begin(), m_aBreakpoints.end(),
                       SameBreakpoint))
            return;
        m_aBreakpoints = std::move(aNew);
        aListeners = m_aBreakpointListeners;
    }
    notifyBreakpoints(std::move(aListeners));
}

void DebugManager::toggleBreakpoint(const OUString& rUrl, sal_Int32 nLine)
{
    std::vector<uno::Reference<XBreakpointListener>> aListeners;
    {
        std::unique_lock aGuard(m_aMutex);
        throwIfDisposed(aGuard);
        const auto nBefore = m_aBreakpoints.size();
        std::erase_if(m_aBreakpoints,
                      [&](const Breakpoint& r) { return r.Url == rUrl && r.Line == nLine; });
        if (m_aBreakpoints.size() == nBefore)
        {
            Breakpoint aBreakpoint;
            aBreakpoint.Id = 0;
            aBreakpoint.Url = rUrl;
            aBreakpoint.Line = nLine;
            aBreakpoint.Enabled = true;
            aBreakpoint.Verified = false;
            m_aBreakpoints.push_back(std::move(aBreakpoint));
        }
        aListeners = m_aBreakpointListeners;
    }
    notifyBreakpoints(std::move(aListeners));
}

void DebugManager::addBreakpointListener(const uno::Reference<XBreakpointListener>& xListener)
{
    if (!xListener.is())
        throw lang::IllegalArgumentException(u"null listener"_ustr, getXWeak(), 0);
    std::unique_lock aGuard(m_aMutex);
    throwIfDisposed(aGuard);
    m_aBreakpointListeners.push_back(xListener);
}

void DebugManager::removeBreakpointListener(const uno::Reference<XBreakpointListener>& xListener)
{
    std::unique_lock aGuard(m_aMutex);
    std::erase(m_aBreakpointListeners, xListener);
}

void DebugManager::disposing(std::unique_lock<std::mutex>& rGuard)
{
    m_aAdapters.clear();
    m_aListeners.clear();
    m_aBreakpointListeners.clear();
    m_aBreakpoints.clear();
    m_aExecutionUrl.clear();
    m_oPending.reset();
    comphelper::WeakComponentImplHelperBase::disposing(rGuard);
}
}
}

extern "C" SAL_DLLPUBLIC_EXPORT uno::XInterface*
com_sun_star_comp_code_DebugManager_get_implementation(uno::XComponentContext*,
                                                        uno::Sequence<uno::Any> const&)
{
    return cppu::acquire(new codeservices::DebugManager);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
