/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

namespace weld
{
class Window;
}

namespace guide
{
class Panel;
struct ExportOptions;

void RunCharacterDialog(weld::Window* pParent, Panel& rPanel);
void RunParagraphDialog(weld::Window* pParent, Panel& rPanel);
void RunFindDialog(weld::Window* pParent, Panel& rPanel, bool bReplace);
void RunLinkDialog(weld::Window* pParent, Panel& rPanel);
void RunImageDialog(weld::Window* pParent, Panel& rPanel);
void RunSnippetsDialog(weld::Window* pParent, Panel& rPanel);
void RunAnchorDialog(weld::Window* pParent, Panel& rPanel);
void RunTopicPropertiesDialog(weld::Window* pParent, Panel& rPanel);
void RunProjectSettingsDialog(weld::Window* pParent, Panel& rPanel);
void RunQuickOpenDialog(weld::Window* pParent, Panel& rPanel);
void RunNewTopicTemplateDialog(weld::Window* pParent, Panel& rPanel);
void RunImportDialog(weld::Window* pParent, Panel& rPanel);
bool RunExportDialog(weld::Window* pParent, Panel& rPanel, ExportOptions& rOptions);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
