// SPDX-License-Identifier: GPL-2.0-or-later
// The menu bar of the Renku OS host (tools/neo98_renku.cpp) keeps the HostMenu
// contract of tools/host_menu.h: the window's thread queues a Request, the
// machine's thread takes it out between two turns of the guest, as the Linux
// and Mac hosts do. The queue is shared between the two threads, so it has a
// lock. Notices are BAlerts.
#pragma once
#include "host_menu.h"
#include <Alert.h>
#include <deque>
#include <mutex>

namespace HostMenu
{
inline std::mutex renku_lock;
inline std::deque<Request> renku_requests;
inline void Post(const Request &request)
{
    std::lock_guard<std::mutex> hold(renku_lock);
    renku_requests.push_back(request);
}
inline bool Next(Request &request)
{
    std::lock_guard<std::mutex> hold(renku_lock);
    if (renku_requests.empty()) return false;
    request = std::move(renku_requests.front());
    renku_requests.pop_front();
    return true;
}
// Information with OK; it does not wait, so the machine runs on.
inline void Notice(const char *title, const char *message, alert_type type = B_INFO_ALERT)
{
    auto *alert = new BAlert(title, message, "OK", nullptr, nullptr, B_WIDTH_AS_USUAL, type);
    alert->SetFlags(alert->Flags() | B_CLOSE_ON_ESCAPE);
    alert->Go(nullptr);
}
}
