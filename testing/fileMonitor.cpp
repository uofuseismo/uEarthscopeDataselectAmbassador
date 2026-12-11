#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <catch2/catch_test_macros.hpp>
#include "uEarthscopeDataselectAmbassador/fileMonitor.hpp"
#include "uEarthscopeDataselectAmbassador/fileMonitorOptions.hpp"
#include "temporaryDirectory.hpp"

using namespace UEarthscopeDataselectAmbassador;
using Testing::TemporaryDirectory;

namespace
{

/// @brief What the external refresher does: write a temporary file in the
///        same directory then rename it over the old one.
void replace(const std::filesystem::path &path, const std::string &contents)
{
    auto temporary = path;
    temporary += ".tmp";
    {
    std::ofstream file(temporary);
    file << contents;
    }
    std::filesystem::rename(temporary, path);
}

[[nodiscard]] FileMonitorOptions makeOptions(const std::filesystem::path &path)
{
    FileMonitorOptions options;
    options.setFile(path);
    options.setSetting("accessTokenFile");
    return options;
}

}

TEST_CASE("UEarthscopeDataselectAmbassador::FileMonitorOptions",
          "[fileMonitor]")
{
    const TemporaryDirectory directory;
    const auto path = directory.write("token", "abc");

    SECTION("Defaults")
    {
        const FileMonitorOptions options;
        REQUIRE_FALSE(options.hasFile());
        REQUIRE_THROWS(options.getFile());
        REQUIRE(options.getSetting() == "undefined setting");
    }

    SECTION("Set and copy")
    {
        FileMonitorOptions options;
        options.setFile(path);
        options.setSetting("accessTokenFile");
        const FileMonitorOptions copy{options};
        REQUIRE(copy.hasFile());
        REQUIRE(copy.getFile() == path);
        REQUIRE(copy.getSetting() == "accessTokenFile");
    }

    SECTION("Invalid")
    {
        FileMonitorOptions options;
        REQUIRE_THROWS_AS(options.setFile(directory.path() / "missing"),
                          std::invalid_argument);
        REQUIRE_FALSE(options.hasFile());
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::FileMonitor - construction",
          "[fileMonitor]")
{
    const TemporaryDirectory directory;

    SECTION("No file set")
    {
        const FileMonitorOptions options;
        REQUIRE_THROWS_AS(FileMonitor(options, nullptr), std::invalid_argument);
    }

    SECTION("Empty file")
    {
        const auto path = directory.write("token", " \n");
        REQUIRE_THROWS_AS(FileMonitor(makeOptions(path), nullptr),
                          std::runtime_error);
    }

    SECTION("File removed after the options were set")
    {
        const auto path = directory.write("token", "abc");
        const auto options = makeOptions(path);
        std::filesystem::remove(path);
        REQUIRE_THROWS_AS(FileMonitor(options, nullptr), std::runtime_error);
    }

    SECTION("Value is trimmed and available before start")
    {
        const auto path = directory.write("token", "header.payload.sig\n");
        const FileMonitor monitor{makeOptions(path), nullptr};
        REQUIRE(monitor.get() == "header.payload.sig");
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::FileMonitor - reload",
          "[fileMonitor]")
{
    const TemporaryDirectory directory;
    const auto path = directory.write("token", "first");
    // Only reload() changes the value
    FileMonitor monitor{makeOptions(path), nullptr};

    SECTION("Unchanged")
    {
        REQUIRE_FALSE(monitor.reload());
        REQUIRE(monitor.get() == "first");
    }

    SECTION("Changed")
    {
        replace(path, "second");
        REQUIRE(monitor.reload());
        REQUIRE(monitor.get() == "second");
        REQUIRE_FALSE(monitor.reload());
    }

    SECTION("Missing or empty keeps the old value and does not throw")
    {
        std::filesystem::remove(path);
        REQUIRE_FALSE(monitor.reload());
        REQUIRE(monitor.get() == "first");
        { std::ofstream file(path); file << "\n"; }
        REQUIRE_FALSE(monitor.reload());
        REQUIRE(monitor.get() == "first");
    }

    SECTION("get() is not blocked by a read stuck on the filesystem")
    {
        // Opening a FIFO for reading blocks until a writer shows up - a
        // stand-in for a hung network mount.
        std::filesystem::remove(path);
        REQUIRE(::mkfifo(path.c_str(), 0600) == 0);
        auto reloading = std::async(std::launch::async,
                                    [&]{ return monitor.reload(); });
        REQUIRE(reloading.wait_for(std::chrono::milliseconds {100})
                == std::future_status::timeout);
        const auto start = std::chrono::steady_clock::now();
        REQUIRE(monitor.get() == "first");
        REQUIRE(std::chrono::steady_clock::now() - start
                < std::chrono::milliseconds {50});
        { std::ofstream writer(path); writer << "second"; }
        REQUIRE(reloading.wait_for(std::chrono::seconds {2})
                == std::future_status::ready);
        REQUIRE(reloading.get());
        REQUIRE(monitor.get() == "second");
    }
}
