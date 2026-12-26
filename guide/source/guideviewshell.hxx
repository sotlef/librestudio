/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <sfx2/viewfac.hxx>
#include <sfx2/viewsh.hxx>
#include <tools/gen.hxx>
#include <vcl/vclptr.hxx>

#include <ifaceids.hxx>


#include <memory>

class SfxItemSet;
class SfxRequest;

namespace weld
{
class Widget;
}

namespace guide
{
class GuidePanel;

class Shell final : public SfxViewShell
{
public:
    SFX_DECL_INTERFACE(GUIDE_INTERFACE_VIEWSH)
    SFX_DECL_VIEWFACTORY(Shell);

    static Shell* Current();

    GuidePanel& Panel() { return *mxPanel; }

    virtual ~Shell() override;

    void Execute(SfxRequest& rReq);
    void GetState(SfxItemSet& rSet);
    bool PrepareClose(bool bUI = true) override;

    bool OpenProject(const OUString& rUrl);
    void NewProject();
    void ShowEditorContextMenu(weld::Widget& rParent, const tools::Rectangle& rArea);
    void ShowTopicContextMenu(weld::Widget& rParent, const tools::Rectangle& rArea,
                              const OUString& rTopicId);

private:
    static void InitInterface_Impl();
    explicit Shell(SfxViewFrame& rFrame, SfxViewShell* pOldSh);

    void InitPanels();
    void SetStatusMessage(const OUString& rMessage);
    void StateChanged();
    void InvalidateFormatState();
    void UpdateWindowTitle();
    bool AskSaveChanges(const OUString& rAction);
    bool DoSaveProject(bool bSaveAs);

    std::vector<OUString> PickOpenFiles();
    OUString PickSaveName(const OUString& rTitle, const OUString& rDefaultName);
    OUString PickExportFile(const OUString& rFormatId, const OUString& rProjectName);
    OUString PickFolder(const OUString& rTitle, const OUString& rStartFolder);

    VclPtr<GuidePanel> mxPanel;
    OUString msMessage;
    OUString msLastFolder;
    static Shell* spInstance;
};
}

typedef guide::Shell guide_Shell;

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
