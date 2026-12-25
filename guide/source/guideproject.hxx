/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "guidetypes.hxx"

#include <rtl/ustring.hxx>

#include <vector>

namespace guide
{
struct GuideTopic
{
    OUString aId;
    OUString aTitle;
    OUString aParent;
    OUString aContent;
    std::vector<ParagraphMeta> aParagraphs;
};

class GuideProject
{
public:
    GuideProject();

    void Reset();
    bool Load(const OUString& rUrl, OUString& rError);
    bool Save(const OUString& rUrl, OUString& rError);

    const OUString& Url() const { return msUrl; }
    OUString DisplayName() const;
    bool IsModified() const { return mbModified; }
    void SetModified(bool bModified) { mbModified = bModified; }

    std::vector<GuideTopic>& Topics() { return maTopics; }
    const std::vector<GuideTopic>& Topics() const { return maTopics; }
    GuideTopic* Find(const OUString& rId);
    const GuideTopic* Find(const OUString& rId) const;
    void RemoveWithChildren(const OUString& rId);
    OUString NewId();

private:
    std::vector<GuideTopic> maTopics;
    OUString msUrl;
    bool mbModified = false;
    sal_Int32 mnNextId = 1;
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
