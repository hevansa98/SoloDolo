// Dolo: Raspberry Pi ADS-B/GNSS bridge for the Solo iPad app.
#include <sys/stat.h>

#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <string>

#include "adsb/aircraft.hpp"
#include "core/clock.hpp"
#include "app/config.hpp"
#include "app/streams.hpp"
#include "core/event_loop.hpp"
#include "gnss/factory.hpp"
#include "server/hub.hpp"
#include "core/log.hpp"
#include "io/net.hpp"
#include "adsb/sbs.hpp"

namespace {

constexpr const char* kDefaultConfigPath = "/etc/dolo/dolo.yaml";

void usage() {
    std::puts("usage: dolo [-c|--config FILE] [--version]\n"
              "  Without --config, /etc/dolo/dolo.yaml is used if present, otherwise built-in defaults.");
}

dolo::Config loadConfig(const std::string& path) {
    if (path.empty()) return {};  // built-in defaults
    return dolo::Config::fromFile(path);
}

dolo::LogLevel parseLevel(const std::string& s) {
    if (s == "debug") return dolo::LogLevel::Debug;
    if (s == "warning") return dolo::LogLevel::Warning;
    if (s == "error") return dolo::LogLevel::Error;
    return dolo::LogLevel::Info;
}

}  // namespace

int main(int argc, char** argv) {
    std::string configPath;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if ((arg == "-c" || arg == "--config") && i + 1 < argc) {
            configPath = argv[++i];
        } else if (arg == "--version") {
            std::puts("dolo " DOLO_VERSION);
            return 0;
        } else {
            usage();
            return arg == "-h" || arg == "--help" ? 0 : 2;
        }
    }

    try {
        struct stat st;
        if (configPath.empty() && stat(kDefaultConfigPath, &st) == 0) configPath = kDefaultConfigPath;
        const dolo::Config cfg = loadConfig(configPath);
        dolo::logThreshold() = parseLevel(cfg.logLevel);
        if (configPath.empty()) LOG_INFO("no config file; using defaults");
        else LOG_INFO("config: %s", configPath.c_str());

        dolo::EventLoop::installSignalHandlers();
        dolo::EventLoop loop;
        dolo::AircraftStore store(cfg.pruneAfterS);

        dolo::Hub hub(loop);
        dolo::streams::defineAll(hub, cfg.gnssEnabled);
        hub.listen(cfg.listenHost, cfg.port);
        if (cfg.debugPort) hub.listenDebug(cfg.listenHost, *cfg.debugPort);

        dolo::TcpClient sbs(loop, "SBS", cfg.sbsHost, cfg.sbsPort);
        sbs.onLine = [&](std::string_view line) {
            if (const auto msg = dolo::parseSbsLine(line)) store.update(msg->icao, msg->fields, dolo::monotonicS());
        };
        sbs.start();

        std::unique_ptr<dolo::GnssReceiver> gnss;
        if (cfg.gnssEnabled) {
            gnss = dolo::makeGnssReceiver(cfg.gnss, loop);
            gnss->onFix = [&](const dolo::GnssState& state) { dolo::streams::publishGnss(hub, state); };
            LOG_INFO("GNSS receiver: %s", gnss->model().c_str());
            gnss->start();
        } else {
            LOG_INFO("GNSS disabled; range/bearing %s", cfg.fallbackLat ? "use ownship_fallback" : "unavailable (set ownship_fallback)");
        }

        loop.every(1.0 / cfg.trafficHz, [&] {
            std::optional<dolo::Ownship> own = gnss ? gnss->state().ownship() : std::nullopt;
            if (!own && cfg.fallbackLat) own = dolo::Ownship{*cfg.fallbackLat, *cfg.fallbackLon, std::nullopt};
            dolo::streams::publishTraffic(hub, store.snapshot(own, dolo::monotonicS()));
        });

        const double startedAt = dolo::monotonicS();
        loop.every(1.0, [&] {
            solodolo::v1::DoloStatus status;
            status.set_uptime_s(static_cast<uint32_t>(dolo::monotonicS() - startedAt));
            status.set_aircraft_tracked(static_cast<uint32_t>(store.size()));
            status.set_clients(static_cast<uint32_t>(hub.clientCount()));
            status.set_adsb_connected(sbs.connected());
            if (gnss) status.set_gnss_receiver(gnss->model());
            dolo::streams::publishStatus(hub, std::move(status));
        });

        LOG_INFO("Dolo %s listening on %s:%d (debug %s)", DOLO_VERSION, cfg.listenHost.c_str(), cfg.port,
                 cfg.debugPort ? std::to_string(*cfg.debugPort).c_str() : "off");
        loop.run();
        LOG_INFO("shutting down");
    } catch (const std::exception& e) {
        LOG_ERROR("%s", e.what());
        return 1;
    }
    return 0;
}
