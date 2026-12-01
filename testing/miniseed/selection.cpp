#include <chrono>
#include <filesystem>
#include <set>
#include <sstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <google/protobuf/util/time_util.h>
#include <libmseed.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/stream_request.pb.h>
#include "uEarthscopeDataselectAmbassador/miniseed/selection.hpp"

using namespace UEarthscopeDataselectAmbassador::MiniSEED;

namespace
{

using TimeWindow = std::pair<std::chrono::nanoseconds, std::chrono::nanoseconds>;

/// 2026-11-25T16:00:00 and 16:02:00 UTC; matches testing/data/uuThreeStations.post
constexpr std::chrono::nanoseconds startTime{std::chrono::seconds{1795622400}};
constexpr std::chrono::nanoseconds endTime{startTime + std::chrono::minutes{2}};

UEarthscopeDataselectAmbassadorAPI::V1::StreamRequest
    makeRequest(const std::string &network, // NOLINT(bugprone-easily-swappable-parameters)
                const std::string &station,
                const std::string &channel,
                const std::optional<std::string> &locationCode)
{
    using google::protobuf::util::TimeUtil;
    UEarthscopeDataselectAmbassadorAPI::V1::StreamRequest request;
    auto *identifier = request.mutable_stream_identifier();
    identifier->set_network(network);
    identifier->set_station(station);
    identifier->set_channel(channel);
    if (locationCode){identifier->set_location_code(*locationCode);}
    *request.mutable_start_time()
        = TimeUtil::NanosecondsToTimestamp(startTime.count());
    *request.mutable_end_time()
        = TimeUtil::NanosecondsToTimestamp(endTime.count());
    return request;
}

/// @result The unique source identifiers libmseed reports for a fixture file.
std::set<std::string> readSourceIdentifiers(const std::filesystem::path &path)
{
    std::set<std::string> result;
    MS3Record *record{nullptr};
    MS3FileParam *fileParameters{nullptr}; // NOLINT(misc-const-correctness)
    const auto fileName = path.string();
    int returnCode{MS_NOERROR};
    while ((returnCode = ms3_readmsr_r(&fileParameters, &record,
                                       fileName.c_str(), 0, 0)) == MS_NOERROR)
    {
        result.emplace(record->sid);
    }
    ms3_readmsr_r(&fileParameters, &record, nullptr, 0, 0); // Cleanup
    REQUIRE(returnCode == MS_ENDOFFILE);
    return result;
}

Selection makeSelection()
{
    Selection selection;
    selection.setNetwork("UU");
    selection.setStation("CTU");
    selection.setChannel("HHZ");
    selection.setLocationCode("01");
    selection.setStartAndEndTime(TimeWindow{startTime, endTime});
    return selection;
}

}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Selection defaults",
          "[miniseed][selection]")
{
    const Selection selection;
    REQUIRE_FALSE(selection.hasNetwork());
    REQUIRE_FALSE(selection.hasStation());
    REQUIRE_FALSE(selection.hasChannel());
    REQUIRE_FALSE(selection.hasLocationCode());
    REQUIRE_FALSE(selection.getStartAndEndTime().has_value());
    REQUIRE_THROWS(selection.getNetwork());
    REQUIRE_THROWS(selection.getStation());
    REQUIRE_THROWS(selection.getChannel());
    REQUIRE_THROWS(selection.getLocationCode());
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Selection codes",
          "[miniseed][selection]")
{
    Selection selection;

    SECTION("valid codes are stored")
    {
        selection.setNetwork("UU");
        selection.setStation("CTU");
        selection.setChannel("HHZ");
        selection.setLocationCode("01");
        REQUIRE(selection.getNetwork() == "UU");
        REQUIRE(selection.getStation() == "CTU");
        REQUIRE(selection.getChannel() == "HHZ");
        REQUIRE(selection.getLocationCode() == "01");
    }

    SECTION("codes are uppercased")
    {
        selection.setNetwork("uu");
        selection.setStation("bmUt");
        selection.setChannel("hhz");
        REQUIRE(selection.getNetwork() == "UU");
        REQUIRE(selection.getStation() == "BMUT");
        REQUIRE(selection.getChannel() == "HHZ");
    }

    SECTION("FDSN source identifier character sets")
    {
        selection.setNetwork("2A");
        selection.setStation("S-001");
        selection.setChannel("HN1");
        REQUIRE(selection.getNetwork() == "2A");
        REQUIRE(selection.getStation() == "S-001");
        REQUIRE(selection.getChannel() == "HN1");
        // Network codes may not contain a dash; nothing may contain an underscore
        REQUIRE_THROWS_AS(selection.setNetwork("X-A"), std::invalid_argument);
        REQUIRE_THROWS_AS(selection.setNetwork("XA_2"), std::invalid_argument);
        REQUIRE_THROWS_AS(selection.setStation("S_1"), std::invalid_argument);
        REQUIRE_THROWS_AS(selection.setChannel("H_Z"), std::invalid_argument);
    }

    SECTION("network and station lengths")
    {
        selection.setNetwork("U");
        selection.setStation("C");
        REQUIRE(selection.getNetwork() == "U");
        REQUIRE(selection.getStation() == "C");
        selection.setNetwork(std::string(8, 'N'));
        selection.setStation(std::string(8, 'S'));
        REQUIRE(selection.getNetwork().size() == 8);
        REQUIRE(selection.getStation().size() == 8);
        REQUIRE_THROWS_AS(selection.setNetwork(std::string(9, 'N')),
                          std::invalid_argument);
        REQUIRE_THROWS_AS(selection.setStation(std::string(9, 'S')),
                          std::invalid_argument);
    }

    SECTION("channels are exactly three characters")
    {
        for (const std::string bad : {"H", "HH", "HHZZ", "H_H_Z"})
        {
            CAPTURE(bad);
            REQUIRE_THROWS_AS(selection.setChannel(bad), std::invalid_argument);
        }
    }

    SECTION("empty codes are rejected")
    {
        REQUIRE_THROWS_AS(selection.setNetwork(""), std::invalid_argument);
        REQUIRE_THROWS_AS(selection.setStation(""), std::invalid_argument);
        REQUIRE_THROWS_AS(selection.setChannel(""), std::invalid_argument);
    }

    SECTION("illegal characters are rejected")
    {
        for (const std::string bad : {"U U", "U*", "U?", "U.", " UU", "U\t"})
        {
            CAPTURE(bad);
            REQUIRE_THROWS_AS(selection.setNetwork(bad), std::invalid_argument);
            REQUIRE_THROWS_AS(selection.setStation(bad), std::invalid_argument);
        }
        for (const std::string bad : {"H Z", "HH*", "HH?", "HH.", "HH-"})
        {
            CAPTURE(bad);
            REQUIRE_THROWS_AS(selection.setChannel(bad), std::invalid_argument);
        }
    }

    SECTION("a failed set leaves the previous value")
    {
        selection.setStation("CTU");
        REQUIRE_THROWS(selection.setStation("C*U"));
        REQUIRE(selection.getStation() == "CTU");
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Selection location code",
          "[miniseed][selection]")
{
    Selection selection;

    SECTION("blank location codes are set")
    {
        for (const std::string blank : {"", " ", "  "})
        {
            CAPTURE(blank);
            Selection blankSelection;
            blankSelection.setLocationCode(blank);
            REQUIRE(blankSelection.hasLocationCode());
        }
    }

    SECTION("location codes")
    {
        for (const std::string code : {"00", "01", "10", "99", "0",
                                       "A0", "S1", "a1", "0-1",
                                       "LOCATION"})
        {
            CAPTURE(code);
            selection.setLocationCode(code);
            std::string upper{code};
            for (auto &c : upper){if (c >= 'a' && c <= 'z'){c = static_cast<char> (c - 'a' + 'A');}}
            REQUIRE(selection.getLocationCode() == upper);
        }
    }

    SECTION("too long")
    {
        REQUIRE_THROWS_AS(selection.setLocationCode(std::string(9, '0')),
                          std::invalid_argument);
    }

    SECTION("illegal characters")
    {
        for (const std::string bad : {"0*", "?", "0.", "0_", "0 1"})
        {
            CAPTURE(bad);
            REQUIRE_THROWS_AS(selection.setLocationCode(bad),
                              std::invalid_argument);
        }
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Selection time window",
          "[miniseed][selection]")
{
    Selection selection;

    SECTION("valid window")
    {
        selection.setStartAndEndTime(TimeWindow{startTime, endTime});
        REQUIRE(selection.getStartAndEndTime() ==
                std::optional<TimeWindow>{TimeWindow{startTime, endTime}});
    }

    SECTION("zero-length window is allowed")
    {
        selection.setStartAndEndTime(TimeWindow{startTime, startTime});
        REQUIRE(selection.getStartAndEndTime() ==
                std::optional<TimeWindow>{TimeWindow{startTime, startTime}});
    }

    SECTION("sub-second precision is kept")
    {
        const auto start = startTime + std::chrono::nanoseconds{1};
        const auto end = endTime + std::chrono::microseconds{500};
        selection.setStartAndEndTime(TimeWindow{start, end});
        REQUIRE(selection.getStartAndEndTime() ==
                std::optional<TimeWindow>{TimeWindow{start, end}});
    }

    SECTION("end before start is rejected and the old window kept")
    {
        selection.setStartAndEndTime(TimeWindow{startTime, endTime});
        REQUIRE_THROWS_AS(
            selection.setStartAndEndTime(TimeWindow{endTime, startTime}),
            std::invalid_argument);
        REQUIRE(selection.getStartAndEndTime() ==
                std::optional<TimeWindow>{TimeWindow{startTime, endTime}});
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Selection source identifier",
          "[miniseed][selection]")
{
    Selection selection;
    selection.setNetwork("UU");
    selection.setStation("CTU");
    selection.setChannel("HHZ");

    SECTION("location code")
    {
        selection.setLocationCode("01");
        REQUIRE(selection.toSourceIdentifier() == "FDSN:UU_CTU_01_H_H_Z");
    }

    SECTION("blank location codes are empty in the SID")
    {
        for (const std::string blank : {"", " ", "  "})
        {
            CAPTURE(blank);
            selection.setLocationCode(blank);
            REQUIRE(selection.toSourceIdentifier() == "FDSN:UU_CTU__H_H_Z");
        }
    }

    SECTION("-- is the FDSN web service spelling of an empty location")
    {
        // The SID spec forbids a literal "--" location code
        selection.setLocationCode("--");
        REQUIRE(selection.toSourceIdentifier() == "FDSN:UU_CTU__H_H_Z");
    }

    SECTION("dashes inside codes survive")
    {
        selection.setStation("S-1");
        selection.setLocationCode("0-1");
        REQUIRE(selection.toSourceIdentifier() == "FDSN:UU_S-1_0-1_H_H_Z");
    }

    SECTION("longest legal identifier")
    {
        selection.setNetwork(std::string(8, 'N'));
        selection.setStation(std::string(8, 'S'));
        selection.setLocationCode(std::string(8, 'L'));
        selection.setChannel("BHE");
        REQUIRE(selection.toSourceIdentifier() ==
                "FDSN:NNNNNNNN_SSSSSSSS_LLLLLLLL_B_H_E");
    }

    SECTION("incomplete selections throw")
    {
        REQUIRE_THROWS(selection.toSourceIdentifier()); // no location
        REQUIRE_THROWS(Selection{}.toSourceIdentifier());
    }

    SECTION("matches a fixture SID")
    {
        // Spelled the way libmseed reports testing/data/uuThreeStations.mseed
        selection.setStation("bmut");
        selection.setLocationCode("01");
        REQUIRE(selection.toSourceIdentifier() == "FDSN:UU_BMUT_01_H_H_Z");
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Selection copy and move",
          "[miniseed][selection]")
{
    auto selection = makeSelection();

    auto check = [](const Selection &s)
    {
        REQUIRE(s.getNetwork() == "UU");
        REQUIRE(s.getStation() == "CTU");
        REQUIRE(s.getChannel() == "HHZ");
        REQUIRE(s.getLocationCode() == "01");
        REQUIRE(s.getStartAndEndTime() ==
                std::optional<TimeWindow>{TimeWindow{startTime, endTime}});
    };

    SECTION("copy constructor is deep")
    {
        Selection copy{selection}; // NOLINT(performance-unnecessary-copy-initialization)
        check(copy);
        copy.setStation("BMUT");
        REQUIRE(selection.getStation() == "CTU");
    }

    SECTION("copy assignment")
    {
        Selection copy;
        copy = selection;
        check(copy);
    }

    SECTION("move constructor")
    {
        const Selection moved{std::move(selection)};
        check(moved);
    }

    SECTION("move assignment")
    {
        Selection moved;
        moved = makeSelection();
        check(moved);
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Selection from message",
          "[miniseed][selection]")
{
    SECTION("fully specified")
    {
        const Selection selection{makeRequest("uu", "ctu", "hhz", "01")};
        REQUIRE(selection.getNetwork() == "UU");
        REQUIRE(selection.getStation() == "CTU");
        REQUIRE(selection.getChannel() == "HHZ");
        REQUIRE(selection.getLocationCode() == "01");
        REQUIRE(selection.getStartAndEndTime() ==
                std::optional<TimeWindow>{TimeWindow{startTime, endTime}});
    }

    SECTION("unset location code is empty in the SID")
    {
        const Selection selection{makeRequest("UU", "CTU", "HHZ", std::nullopt)};
        REQUIRE(selection.toSourceIdentifier() == "FDSN:UU_CTU__H_H_Z");
    }

    SECTION("blank location code is empty in the SID")
    {
        for (const std::string blank : {"", "  "})
        {
            CAPTURE(blank);
            const Selection selection{makeRequest("UU", "CTU", "HHZ", blank)};
            REQUIRE(selection.toSourceIdentifier() == "FDSN:UU_CTU__H_H_Z");
        }
    }

    SECTION("-- location code is empty in the SID")
    {
        const Selection selection{makeRequest("UU", "CTU", "HHZ", "--")};
        REQUIRE(selection.toSourceIdentifier() == "FDSN:UU_CTU__H_H_Z");
    }

    SECTION("missing start or end time")
    {
        auto request = makeRequest("UU", "CTU", "HHZ", "01");
        SECTION("start")
        {
            request.clear_start_time();
            REQUIRE_THROWS_AS(Selection{request}, std::invalid_argument);
        }
        SECTION("end")
        {
            request.clear_end_time();
            REQUIRE_THROWS_AS(Selection{request}, std::invalid_argument);
        }
    }

    SECTION("missing stream identifier")
    {
        auto request = makeRequest("UU", "CTU", "HHZ", "01");
        request.clear_stream_identifier();
        REQUIRE_THROWS_AS(Selection{request}, std::invalid_argument);
    }

    SECTION("missing network, station, or channel")
    {
        auto request = makeRequest("UU", "CTU", "HHZ", "01");
        SECTION("network")
        {
            request.mutable_stream_identifier()->clear_network();
            REQUIRE_THROWS_AS(Selection{request}, std::invalid_argument);
        }
        SECTION("station")
        {
            request.mutable_stream_identifier()->clear_station();
            REQUIRE_THROWS_AS(Selection{request}, std::invalid_argument);
        }
        SECTION("channel")
        {
            request.mutable_stream_identifier()->clear_channel();
            REQUIRE_THROWS_AS(Selection{request}, std::invalid_argument);
        }
    }

    SECTION("invalid codes")
    {
        REQUIRE_THROWS_AS(Selection{makeRequest("U*", "CTU", "HHZ", "01")},
                          std::invalid_argument);
        REQUIRE_THROWS_AS(Selection{makeRequest("UU", "CTU", "HH", "01")},
                          std::invalid_argument);
        REQUIRE_THROWS_AS(Selection{makeRequest("UU", "CTU", "HHZ", "000000001")},
                          std::invalid_argument);
    }

    SECTION("end before start")
    {
        using google::protobuf::util::TimeUtil;
        auto request = makeRequest("UU", "CTU", "HHZ", "01");
        *request.mutable_end_time()
            = TimeUtil::NanosecondsToTimestamp(
                 (startTime - std::chrono::seconds{1}).count());
        REQUIRE_THROWS_AS(Selection{request}, std::invalid_argument);
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Selection matches libmseed",
          "[miniseed][selection]")
{
    const std::filesystem::path dataDirectory{TESTING_DATA_DIRECTORY};

    auto toSID = [](const std::string &line)
    {
        // NET STA LOC CHA start end - the dataselect POST body form
        std::istringstream stream{line};
        std::string network, station, location, channel;
        stream >> network >> station >> location >> channel;
        Selection selection;
        selection.setNetwork(network);
        selection.setStation(station);
        selection.setLocationCode(location);
        selection.setChannel(channel);
        return selection.toSourceIdentifier();
    };

    SECTION("every requested stream was returned")
    {
        const auto sids
            = readSourceIdentifiers(dataDirectory/"uuThreeStations.mseed");
        REQUIRE(sids.size() == 3);
        for (const std::string line : {"UU CWU 01 EHZ", "UU CTU 01 HHZ",
                                       "UU BMUT 01 HHZ"})
        {
            CAPTURE(line);
            REQUIRE(sids.contains(toSID(line)));
        }
    }

    SECTION("the missing stream is detectable")
    {
        const auto sids
            = readSourceIdentifiers(dataDirectory/"uuMissingChannel.mseed");
        REQUIRE(sids.size() == 2);
        REQUIRE(sids.contains(toSID("UU CTU 01 HHZ")));
        REQUIRE(sids.contains(toSID("UU BMUT 01 HHZ")));
        REQUIRE_FALSE(sids.contains(toSID("UU CWU 01 HHZ")));
    }

    SECTION("case and blank locations do not matter for the request")
    {
        const auto sids
            = readSourceIdentifiers(dataDirectory/"uuThreeStations.mseed");
        REQUIRE(sids.contains(toSID("uu ctu 01 hhz")));
        // The wrong location must not match
        REQUIRE_FALSE(sids.contains(toSID("UU CTU -- HHZ")));
        REQUIRE_FALSE(sids.contains(toSID("UU CTU 00 HHZ")));
    }
}
