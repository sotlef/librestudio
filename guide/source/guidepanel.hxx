/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "guideproject.hxx"

#include <com/sun/star/guide/GuideBlock.hpp>
#include <com/sun/star/guide/GuideProjectSettings.hpp>
#include <com/sun/star/guide/XGuideContent.hpp>
#include <com/sun/star/guide/XGuideProject.hpp>
#include <com/sun/star/guide/XGuideProjectFactory.hpp>

#include <vcl/InterimItemWindow.hxx>
#include <vcl/timer.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Entry.hxx>
#include <functional>
#include <memory>
#include <utility>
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

struct ExportOptions
{
    OUString aFormatId = u"html"_ustr;
    std::vector<OUString> aIncluded;
};

struct TopicTemplateInfo
{
    OUString aId;
    OUString aName;
    OUString aTitle;
    com::sun::star::uno::Sequence<com::sun::star::guide::GuideBlock> aContent;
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

    bool HasProjectFile() const;
    OUString ProjectUrl() const;
    OUString ProjectName() const;
    const GuideProjectSettings& ProjectSettings() const;
    bool ApplyProjectSettings(const GuideProjectSettings& rSettings, OUString& rError);
    bool IsModified() const;
    bool HasTopics() const;
    bool HasCurrentTopic() const { return !m_sCurrentId.isEmpty(); }
    const std::vector<GuideTopic>& Topics() const;
    const GuideTopic* FindTopic(const OUString& rId) const;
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
    void AddTopicFromTemplate(const OUString& rTitle,
                              const com::sun::star::uno::Sequence<com::sun::star::guide::GuideBlock>&
                                  rContent,
                              bool bChild);
    std::vector<TopicTemplateInfo> TopicTemplates() const;
    OUString PreviewTemplateText(
        const OUString& rTitle,
        const com::sun::star::uno::Sequence<com::sun::star::guide::GuideBlock>& rContent) const;
    bool ImportDocument(const OUString& rUrl, int nSplitLevel, bool bReplace, sal_Int32& rCount,
                        OUString& rError);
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
    std::vector<OUString> DefaultExportTopics() const;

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

    void EnsureCache() const;
    void InvalidateCache() { m_bCacheValid = false; }
    OUString CurrentTopicMarkdown() const;
    com::sun::star::uno::Sequence<com::sun::star::guide::GuideBlock>
        EditorBlocks() const;
    com::sun::star::uno::Reference<com::sun::star::guide::XGuideContent>
        CreateContentFromEditor() const;
    OUString AddAssetData(const OString& rData, const OUString& rSuggestedName);
    void CommitCurrentTopic();
    void ActivateLink(const OUString& rTarget);
    OUString LinkTooltip(const OUString& rTarget) const;
    void ShowTopic(const OUString& rId);
    void NotifyTopicListChanged();
    void NotifyCurrentTopicChanged();
    void NotifyTopicTitleChanged(const OUString& rId, const OUString& rTitle);
    void MarkModified();
    void NotifyChanged();
    void NotifyFormatChanged();
    void UpdateEditorScrollBar();
    void Say(const OUString& rMessage) const;

    com::sun::star::uno::Reference<com::sun::star::guide::XGuideProjectFactory> m_xProjectFactory;
    com::sun::star::uno::Reference<com::sun::star::guide::XGuideProject> m_xProject;

    mutable std::vector<GuideTopic> m_aUiTopics;
    mutable GuideProjectSettings m_aUiSettings;
    mutable OUString m_aUiUrl;
    mutable OUString m_aUiTitle;
    mutable bool m_bCacheValid = false;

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
