
#include "mrvNetwork/mrvSignalingClient.h"

#include "mrvFl/mrvIO.h"

#include "mrvOS/mrvOS.h"

#include "mrvCore/mrvFile.h"
#include "mrvCore/mrvHome.h"
#include "mrvCore/mrvLicensing.h"
#include "mrvCore/mrvUtil.h"

#include <tlCore/StringFormat.h>

#include <chrono>
#include <iostream>
#include <random>
#include <string>
#include <thread>

#include "mrvWidgets/mrViewer.h"

namespace
{
    const char* kModule = "wss ";
}

namespace mrv
{
    namespace
    {
        std::string findWebRTCCaBundle()
        {
            // 1. Bundled CA bundle takes priority so shipped builds are self-contained.
            const std::string bundled = mrv::rootpath() + "/certs/cacert.pem";
            if (mrv::file::isReadable(bundled))
                return bundled;

            // 2. Explicit environment overrides for proxies, custom CAs, or
            //    debugging.
            for (const char* var : {"MRV2_CA_BUNDLE", "SSL_CERT_FILE"})
            {
                if (const char* env = fl_getenv(var); env && *env)
                {
                    if (mrv::file::isReadable(env))
                        return env;
                }
            }

            // 3. Per-OS fallback candidates.
            const std::vector<const char*> candidates = {
#if defined(__linux__)
                "/etc/ssl/certs/ca-certificates.crt",
                "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
                "/etc/ssl/cert.pem",
#elif defined(__APPLE__)
#if defined(__x86_64__)
                "/usr/local/etc/openssl@3/cert.pem",
                "/usr/local/etc/openssl/cert.pem",
#else
                "/opt/homebrew/etc/openssl@3/cert.pem",
                "/opt/homebrew/etc/openssl/cert.pem",
#endif
                "/opt/local/etc/openssl/cert.pem",
                "/etc/ssl/cert.pem",
#endif
            };

            for (const char* path : candidates)
            {
                if (path && mrv::file::isReadable(path))
                return path;
            }

            // Windows / no readable bundle: let libdatachannel/OpenSSL use its default store.
            return {};
        }
    } // namespace


    void SignalingClient::connect(const std::string& studio,
                                  const std::string& roomId,
                                  const std::string& player)
    {
        std::string token = request_webrtc_ticket();
        if (token.empty())
        {
            std::string msg = _("Cannot connect to WebRTC: User is not authorized or "
                                "license expired");
            LOG_ERROR(msg);
            return;
        }

        if (player.empty())
            playerId = "player_" + mrv::username() + "_" +
                       generateRandomLetters(4);
        else
            playerId = player;

        std::string server = App::ui->uiPrefs->WebRTCSignalingServer->value();

        if (server.empty())
        {
            std::string msg = _("No Signaling server set.  Please update Preferences->WebRTC->Signaling");
            LOG_ERROR(msg);
            return;
        }

        if (studio.empty())
        {
            std::string msg = _("No Web RTC Studio set.  Please update Preferences->WebRTC->Studio");
            LOG_ERROR(msg);
            return;
        }

        const std::string url = server + "/" + studio + "_" + roomId +
                                "/" + playerId + "?token=" + token;

        std::string msg = string::Format(_("The room ID is: {0}")).arg(roomId);
        LOG_STATUS(msg);

        msg = string::Format(_("The player ID is: {0}")).arg(playerId);
        LOG_STATUS(msg);

        rtc::WebSocketConfiguration config;

        const std::string caLocation = findWebRTCCaBundle();
        if (!caLocation.empty())
        {
            LOG_STATUS("Using cacert " << caLocation);
            config.caCertificatePemFile = caLocation;
        }

        websocket = std::make_shared<rtc::WebSocket>(config);

        websocket->onOpen([]() {
            LOG_INFO("WebSocket connected, signaling ready");
        });

        websocket->onClosed([]() {
            LOG_INFO("WebSocket closed");
        });

        websocket->onError([](const std::string &error) {
            LOG_ERROR("WebSocket failed: " << error);
        });

        websocket->onMessage([&](std::variant<rtc::binary, std::string> data) {
            if (!std::holds_alternative<std::string>(data))
                return;

            nlohmann::json message = nlohmann::json::parse(std::get<std::string>(data));
            handleMessage(message);
        });

        websocket->open(url);

        while (!websocket->isOpen()) {
            if (websocket->isClosed())
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    void SignalingClient::send(const SignalingMessage& msg)
    {
        nlohmann::json j;

        j["id"] = msg.peerId;
        j["type"] = msg.type;

        if (!msg.sdp.empty())
            j["sdp"] = msg.sdp;

        if (!msg.candidate.empty())
            j["candidate"] = msg.candidate;

        if (!msg.mid.empty())
            j["mid"] = msg.mid;

        websocket->send(j.dump());
    }

    void SignalingClient::handleMessage(nlohmann::json message)
    {
        std::string sender_id = message.value("id", "unknown");
        std::string type      = message.value("type", "");

        if (type == "init_mesh") {
            auto peers = message["peers"].get<std::vector<std::string>>();
            for (auto& peer_id : peers)
                if (onInitPeer) onInitPeer(peer_id, /*isOfferer=*/true);
        }
        else if (type == "new_peer") {
            // They'll send us an offer; nothing to do except log
            if (onInitPeer) onInitPeer(sender_id, /*isOfferer=*/false);
        }
        else if (type == "offer") {
            LOG_STATUS("[" << playerId << "] Received offer from "
                       << sender_id << ".  Generating ANSWER.");
            if (onOffer) onOffer(sender_id, message["sdp"].get<std::string>());
        }
        else if (type == "answer") {
            LOG_STATUS("[" << playerId << "] Received answer from "
                       << sender_id
                       << ". WebRTC Tunnel OPEN!");
            if (onAnswer) onAnswer(sender_id, message["sdp"].get<std::string>());
        }
        else if (type == "candidate") {
            rtc::Candidate c(message["candidate"].get<std::string>(),
                             message["mid"].get<std::string>());
            if (onRemoteCandidate) onRemoteCandidate(sender_id, c);
        }
        else if (type == "peer_disconnected") {
            if (onPeerDisconnected) onPeerDisconnected(sender_id);
        }
        else if (type == "error") {
            std::string err = message["message"];
            LOG_ERROR(err);
        }
        else if (type == "warning") {
            std::string err = message["message"];
            LOG_WARNING(err);
        }
    }

}
