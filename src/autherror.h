// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <KAuth/ActionReply>
#include <KAuth/ExecuteJob>
#include <KLocalizedString>

inline QString authErrorText(const KAuth::ExecuteJob *job)
{
    const auto detail = job->errorText();
    if (!detail.trimmed().isEmpty()) return detail;
    switch (job->error()) {
    case KAuth::ActionReply::AuthorizationDeniedError:
        return i18n("Authorization was denied.");
    case KAuth::ActionReply::UserCancelledError:
        return i18n("Authorization was cancelled.");
    default:
        return i18n("The bootloader helper failed (error %1).", job->error());
    }
}
