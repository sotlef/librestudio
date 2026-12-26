/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "guideexport.hxx"
#include "guideimport.hxx"

#include <vcl/InterimItemWindow.hxx>
#include <vcl/timer.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Entry.hxx>
#include <functional>
#include <memory>
#include <vector>

namespace weld
{
class CustomWeld;
class ScrolledWindow;
}

namespace guide
{
class GuideEditView;

class TopicListListener
{
public:
    virtual ~TopicListListener() = default;
    virtual void TopicListChanged() = 0;
    virtual void CurrentTopicChanged(const OUString& rId) = 0;
    virtual void TopicTitleChanged(const OUString& rId, const OUString& rTitle) = 0;
};

struct TopicProperties
{
    OUString aId;
    OUString aTitle;
    OUString aKeywords;
    OUString aDescription;
    TopicStatus eStatus = TopicStatus::Draft;
    bool bExcluded = false;
};

class GuidePanel final : public InterimItemWindow
{
public:
    explicit GuidePanel(vcl::Window* pParent);
    ~GuidePanel() override;
    void dispose() override;

    void SetMessageHandler(std::function<void(const OUString&)> aHandler)
    {
        m_aMessageHdl = std::move(aHandler);
    }
    void SetChangedHandler(std::function<void()> aHandler)
    {
        m_aChangedHdl = std::move(aHandler);
    }
    void SetFormatChangedHandler(std::function<void()> aHandler)
    {
        m_aFormatChangedHdl = std::move(aHandler);
    }
    void SetExternalLinkHandler(std::function<void(const OUString&)> aHandler)
    {
        m_aExternalLinkHdl = std::move(aHandler);
    }

    void NewProject();
    bool OpenProject(const OUString& rUrl);
    bool SaveProject(const OUString& rUrl);

    bool HasProjectFile() const { return !m_aProject.Url().isEmpty(); }
    const OUString& ProjectUrl() const { return m_aProject.Url(); }
    OUString ProjectName() const { return m_aProject.ProjectTitle(); }
    const GuideProjectSettings& ProjectSettings() const { return m_aProject.Settings(); }
    bool ApplyProjectSettings(const GuideProjectSettings& rSettings, OUString& rError);
    bool IsModified() const { return m_aProject.IsModified(); }
    bool HasTopics() const { return !m_aProject.Topics().empty(); }
    bool HasCurrentTopic() const { return !m_sCurrentId.isEmpty(); }
    const std::vector<GuideTopic>& Topics() const { return m_aProject.Topics(); }
    const GuideTopic* FindTopic(const OUString& rId) const { return m_aProject.Find(rId); }
    const GuideTopic* CurrentTopic() const;
    const OUString& CurrentTopicId() const { return m_sCurrentId; }
    void SelectTopic(const OUString& rId);
    bool ApplyTopicProperties(const OUString& rOldId, const TopicProperties& rProps,
                              OUString& rError);
    void SetTopicListListener(TopicListListener* pListener) { mpTopicListListener = pListener; }
    void ClearTopicListListener(const TopicListListener* pListener)
    {
        if (mpTopicListListener == pListener)
            mpTopicListListener = nullptr;
    }

    void AddTopic(bool bChild);
    void AddTopicFromTemplate(const OUString& rTitle, const OUString& rContent, bool bChild);
    OUString PreviewTemplateText(const OUString& rTitle, const OUString& rContent) const;
    bool ImportTopics(const std::vector<ImportedTopic>& rTopics,
                      const std::vector<ImportedAsset>& rAssets, bool bReplace, OUString& rError);
    void RequestRenameTopic();
    void DeleteTopic();
    bool MoveTopicUp();
    bool MoveTopicDown();
    bool PromoteTopic();
    bool DemoteTopic();
    bool DuplicateTopic();
    bool CanMoveTopicRelative(const OUString& rId, const OUString& rTargetId, bool bInto,
                              bool bAfter) const;
    bool MoveTopicRelative(const OUString& rId, const OUString& rTargetId, bool bInto, bool bAfter);
    std::vector<std::pair<OUString, OUString>> TopicPathChoices() const;
    std::vector<OUString> DefaultExportTopics() const { return DefaultExportSelection(m_aProject); }

    void ToggleBold();
    void ToggleItalic();
    void ToggleUnderline();
    void ToggleStrikeout();
    void ToggleSuperscript();
    void ToggleSubscript();
    void ApplyParagraphStyle(ParagraphStyle eStyle);
    void ApplyAlignment(int nAlign);
    void ChangeIndent(int nDelta);
    void ToggleBulletList();
    void ToggleNumberedList();
    void InsertHorizontalRule();
    void InsertLink(const OUString& rText, const OUString& rTarget);
    void InsertAnchor(const OUString& rName);
    bool InsertImageFile(const OUString& rFileUrl, const OUString& rCaption,
                         sal_Int32 nWidthPx, OUString& rError);
    std::vector<std::pair<OUString, OUString>> TopicChoices() const;
    std::vector<std::pair<OUString, OUString>> SnippetChoices() const;
    void SaveSnippet(const OUString& rTitle, const OUString& rContent);
    void InsertSnippet(const OUString& rId);
    void DeleteSnippet(const OUString& rId);
    void UndoEdit();
    void RedoEdit();
    void CutSelection();
    void CopySelection();
    void PasteSelection();
    void SelectAllText();

    FindDialogState& FindState() { return m_aFindState; }
    bool FindNext(bool bBackward);
    OUString SelectedText() const;
    GuideEditView& Editor();

    bool ExportProject(const OUString& rOutputUrl, const ExportOptions& rOptions, OUString& rError);
    bool PrintProject(bool bCurrentTopic, OUString& rError);
    void FocusEditor();
    void ShowMessage(const OUString& rMessage) const { Say(rMessage); }

private:
    DECL_LINK(TitleChangedHdl, weld::TextWidget&, void);
    DECL_LINK(EditorModifiedHdl, LinkParamNone*, void);
    DECL_LINK(EditorScrollHdl, weld::ScrolledWindow&, void);
    DECL_LINK(AutosaveHdl, Timer*, void);

    void CommitCurrentTopic();
    std::map<OUString, OUString>
        RenderExportBodies(const std::vector<const GuideTopic*>& rOrder,
                           ExportFormat eFormat, bool& rOk);
    void ActivateLink(const OUString& rTarget);
    void ShowTopic(const OUString& rId);
    void NotifyTopicListChanged();
    void NotifyCurrentTopicChanged();
    void NotifyTopicTitleChanged(const OUString& rId, const OUString& rTitle);
    void MarkModified();
    void NotifyChanged();
    void NotifyFormatChanged();
    void UpdateEditorScrollBar();
    void Say(const OUString& rMessage) const;

    GuideProject m_aProject;
    OUString m_sCurrentId;
    bool m_bSyncing = false;
    TopicListListener* mpTopicListListener = nullptr;

    std::unique_ptr<weld::Entry> m_xTitle;
    std::unique_ptr<weld::ScrolledWindow> m_xEditorScroll;
    std::unique_ptr<GuideEditView> m_xEditor;
    std::unique_ptr<weld::CustomWeld> m_xEditWeld;
    std::function<void(const OUString&)> m_aMessageHdl;
    std::function<void()> m_aChangedHdl;
    std::function<void()> m_aFormatChangedHdl;
    std::function<void(const OUString&)> m_aExternalLinkHdl;
    FindDialogState m_aFindState;
    bool m_bSyncingScroll = false;
    Timer m_aAutosaveTimer{ "guide::GuidePanel::Autosave" };
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
