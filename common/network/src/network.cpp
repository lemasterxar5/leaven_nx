// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <lsfg/common/network.hpp>

#include <lsfg/common/language.hpp>

#include <curl/curl.h>
#include <switch.h>

namespace lsfg::network {
namespace {

using language::english;
using language::format;

struct Transfer {
    std::string* out;
    std::size_t most;
    const std::atomic<bool>* stop;
    const std::function<void(std::size_t)>* received;

    static std::size_t write(char* const data, std::size_t, const std::size_t size, void* const self) {
        auto* const transfer = static_cast<Transfer*>(self);
        if (transfer->out->size() + size > transfer->most) {
            return 0;
        }
        transfer->out->append(data, size);
        if (*transfer->received) {
            (*transfer->received)(transfer->out->size());
        }
        return size;
    }
    static int going(void* const self, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
        return *static_cast<Transfer*>(self)->stop ? 1 : 0;
    }
};

} // namespace

Answer fetch(const std::string& url, std::string& out, const std::size_t most, const std::atomic<bool>& stop,
    const std::function<void(std::size_t)>& received, const std::string* const body) {
    CURL* const curl = curl_easy_init();
    if (curl == nullptr) {
        return {english("There is not enough memory to use the network."), 0};
    }
    Transfer transfer{&out, most, &stop, &received};
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "leaven_nx");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    // Never without encryption, nor with a certificate nobody vouches for.
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS));
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS));
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 200L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 20L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &Transfer::write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &transfer);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, &Transfer::going);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &transfer);
    curl_slist* headers = nullptr;
    if (body != nullptr) {
        headers = curl_slist_append(headers, "Content-Type: application/json");
        headers = curl_slist_append(headers, "Expect:");
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body->size()));
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body->c_str());
    }
    const CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    switch (code) {
    case CURLE_OK:
        return {{}, status};
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_CONNECT:
    case CURLE_OPERATION_TIMEDOUT:
        return {english("GitHub does not answer. Is the console connected to the internet?"), status};
    case CURLE_HTTP_RETURNED_ERROR:
        return {status == 403 || status == 429
                ? english("GitHub asks to wait: too many checks from this network. Try again in an hour.")
                : format(english("GitHub answered with an error (%s)."), std::to_string(status).c_str()),
            status};
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_CACERT_BADFILE:
        return {english("The secure connection could not be checked. Look at the console's date and time."), status};
    default:
        return {format(english("The connection failed: %s."), curl_easy_strerror(code)), status};
    }
}

bool connected() {
    if (R_FAILED(nifmInitialize(NifmServiceType_User))) {
        return false;
    }
    NifmInternetConnectionType type{};
    std::uint32_t strength = 0;
    NifmInternetConnectionStatus status{};
    const bool up = R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &strength, &status))
        && status == NifmInternetConnectionStatus_Connected;
    nifmExit();
    return up;
}

} // namespace lsfg::network
