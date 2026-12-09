#include <bit>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <google/protobuf/util/time_util.h>
#include <libmseed.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/data_type.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/packet.pb.h>
#include "uEarthscopeDataselectAmbassador/miniseed/packet.hpp"
#include "uEarthscopeDataselectAmbassador/miniseed/selection.hpp"

using namespace UEarthscopeDataselectAmbassador::MiniSEED;
namespace UAPI = UEarthscopeDataselectAmbassadorAPI::V1;

namespace
{

using TimeWindow = std::pair<std::chrono::nanoseconds, std::chrono::nanoseconds>;

/// 2026-11-25T16:00:00 UTC; matches testing/data/uuThreeStations.post
constexpr std::chrono::nanoseconds startTime{std::chrono::seconds{1795622400}};
constexpr std::chrono::nanoseconds endTime{startTime + std::chrono::minutes{2}};
/// 100 sps
constexpr std::chrono::nanoseconds samplingPeriod{std::chrono::milliseconds{10}};
/// 120 s at 100 sps with an inclusive end time
constexpr int64_t expectedSamples{12001};

const std::filesystem::path dataDirectory{TESTING_DATA_DIRECTORY};

std::string readFile(const std::filesystem::path &path)
{
    std::ifstream file{path, std::ios::binary};
    REQUIRE(file.good());
    return {std::istreambuf_iterator<char>{file},
            std::istreambuf_iterator<char>{}};
}

Selection makeSelection(const std::string &network, // NOLINT(bugprone-easily-swappable-parameters)
                        const std::string &station,
                        const std::string &locationCode,
                        const std::string &channel,
                        const std::optional<TimeWindow> &window
                            = TimeWindow{startTime, endTime})
{
    Selection selection;
    selection.setNetwork(network);
    selection.setStation(station);
    selection.setLocationCode(locationCode);
    selection.setChannel(channel);
    if (window){selection.setStartAndEndTime(*window);}
    return selection;
}

/// @result Little-endian bytes from the wire decoded to host samples.
template<typename T>
std::vector<T> decode(const std::string &data)
{
    REQUIRE(data.size() % sizeof(T) == 0);
    std::vector<T> result(data.size()/sizeof(T));
    std::memcpy(result.data(), data.data(), data.size());
    if (std::endian::native == std::endian::big)
    {
        using Bits = std::conditional_t<sizeof(T) == 4, uint32_t, uint64_t>;
        for (auto &value : result)
        {
            value = std::bit_cast<T>(std::byteswap(std::bit_cast<Bits>(value)));
        }
    }
    return result;
}

std::chrono::nanoseconds toNanoseconds(const UAPI::Packet &message)
{
    return std::chrono::nanoseconds{
        google::protobuf::util::TimeUtil::TimestampToNanoseconds(
            message.start_time())};
}

/// @result libmseed's own decoding of every sample for this SID, in file order.
std::vector<int32_t> referenceSamples(const std::filesystem::path &path,
                                      const std::string &sid)
{
    std::vector<int32_t> result;
    MS3Record *record{nullptr};
    MS3FileParam *fileParameters{nullptr}; // NOLINT(misc-const-correctness)
    const auto fileName = path.string();
    while (ms3_readmsr_r(&fileParameters, &record, fileName.c_str(),
                         MSF_UNPACKDATA, 0) == MS_NOERROR)
    {
        if (sid == record->sid)
        {
            REQUIRE(record->sampletype == 'i');
            const auto *samples = static_cast<const int32_t *> (record->datasamples);
            result.insert(result.end(), samples, samples + record->numsamples);
        }
    }
    ms3_readmsr_r(&fileParameters, &record, nullptr, 0, 0); // Cleanup
    return result;
}

void appendRecord(char *record, int length, void *handlerData)
{
    static_cast<std::string *> (handlerData)->append(record, length);
}

/// @brief Packs samples into miniSEED 3 records with libmseed.
template<typename T>
std::string packMiniSEED(const std::vector<T> &samples,
                         const char sampleType, // NOLINT(bugprone-easily-swappable-parameters)
                         const int16_t encoding,
                         const double samplingRate)
{
    std::string payload;
    MS3Record *record{msr3_init(nullptr)};
    REQUIRE(record != nullptr);
    std::strncpy(record->sid, "FDSN:UU_CTU_01_H_H_Z", LM_SIDLEN - 1);
    record->reclen = 512;
    record->pubversion = 1;
    record->encoding = encoding;
    record->starttime = startTime.count();
    record->samprate = samplingRate;
    // libmseed only reads the samples when packing
    record->datasamples = const_cast<T *> (samples.data()); // NOLINT(cppcoreguidelines-pro-type-const-cast)
    record->numsamples = static_cast<int64_t> (samples.size());
    record->samplecnt = record->numsamples;
    record->sampletype = sampleType;
    int64_t packedSamples{0};
    const auto nRecords = msr3_pack(record, appendRecord, &payload,
                                    &packedSamples, MSF_FLUSHDATA, 0);
    record->datasamples = nullptr; // Not ours to free
    msr3_free(&record);
    REQUIRE(nRecords > 0);
    REQUIRE(packedSamples == static_cast<int64_t> (samples.size()));
    return payload;
}

}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Packet three stations",
          "[miniseed][packet]")
{
    const auto path = dataDirectory/"uuThreeStations.mseed";
    const auto payload = readFile(path);
    for (const auto &[station, channel] :
         std::vector<std::pair<std::string, std::string>>
         {{"CWU", "EHZ"}, {"CTU", "HHZ"}, {"BMUT", "HHZ"}})
    {
        CAPTURE(station, channel);
        const auto selection = makeSelection("UU", station, "01", channel);
        const auto extraction = Packet::extract(payload, selection);
        REQUIRE(extraction.has_value());
        REQUIRE_FALSE(extraction->payloadTruncated);
        REQUIRE_FALSE(extraction->packets.empty());

        std::vector<int32_t> samples;
        auto expectedStart = startTime;
        for (const auto &packet : extraction->packets)
        {
            REQUIRE(packet.dataType() == Packet::DataType::Int32);
            REQUIRE(packet.samplingRate() == 100);
            // Contiguous: each packet starts where the previous one ended
            REQUIRE(packet.startTime() == expectedStart);
            const auto message = packet.toMessage<UAPI::Packet>();
            REQUIRE(message.data_type() == UAPI::DataType::DATA_TYPE_INTEGER_32);
            REQUIRE(message.sampling_rate() == 100);
            REQUIRE(toNanoseconds(message) == packet.startTime());
            REQUIRE(message.data().size() == 4*message.number_of_samples());
            const auto packetSamples = decode<int32_t>(message.data());
            samples.insert(samples.end(),
                           packetSamples.begin(), packetSamples.end());
            expectedStart = expectedStart
                          + message.number_of_samples()*samplingPeriod;
        }
        REQUIRE(static_cast<int64_t> (samples.size()) == expectedSamples);
        // Bit-for-bit what libmseed decodes from the file
        REQUIRE(samples == referenceSamples(path, selection.toSourceIdentifier()));
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Packet missing channel",
          "[miniseed][packet]")
{
    // EarthScope returned HTTP 200 for uuMissingChannel.post but omitted CWU
    const auto payload = readFile(dataDirectory/"uuMissingChannel.mseed");

    SECTION("returned streams")
    {
        for (const std::string station : {"CTU", "BMUT"})
        {
            CAPTURE(station);
            const auto extraction
                = Packet::extract(payload,
                                  makeSelection("UU", station, "01", "HHZ"));
            REQUIRE(extraction.has_value());
            REQUIRE_FALSE(extraction->payloadTruncated);
            int64_t nSamples{0};
            for (const auto &packet : extraction->packets)
            {
                nSamples = nSamples
                         + packet.toMessage<UAPI::Packet>().number_of_samples();
            }
            REQUIRE(nSamples == expectedSamples);
        }
    }

    SECTION("omitted stream is no data")
    {
        const auto extraction
            = Packet::extract(payload, makeSelection("UU", "CWU", "01", "HHZ"));
        REQUIRE_FALSE(extraction.has_value());
        REQUIRE(extraction.error() == Packet::ExtractError::NoData);
    }

    SECTION("wrong location code is no data")
    {
        const auto extraction
            = Packet::extract(payload, makeSelection("UU", "CTU", "", "HHZ"));
        REQUIRE_FALSE(extraction.has_value());
        REQUIRE(extraction.error() == Packet::ExtractError::NoData);
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Packet time windows",
          "[miniseed][packet]")
{
    const auto payload = readFile(dataDirectory/"uuThreeStations.mseed");
    const auto all
        = Packet::extract(payload,
                          makeSelection("UU", "CTU", "01", "HHZ", std::nullopt));
    REQUIRE(all.has_value());

    SECTION("no time window returns every record")
    {
        const auto windowed
            = Packet::extract(payload, makeSelection("UU", "CTU", "01", "HHZ"));
        REQUIRE(windowed.has_value());
        REQUIRE(windowed->packets.size() == all->packets.size());
    }

    SECTION("a narrow window returns only overlapping records, untrimmed")
    {
        const TimeWindow window{startTime + std::chrono::seconds{30},
                                startTime + std::chrono::seconds{31}};
        const auto extraction
            = Packet::extract(payload,
                              makeSelection("UU", "CTU", "01", "HHZ", window));
        REQUIRE(extraction.has_value());
        REQUIRE_FALSE(extraction->packets.empty());
        REQUIRE(extraction->packets.size() < all->packets.size());
        for (const auto &packet : extraction->packets)
        {
            const auto n = packet.toMessage<UAPI::Packet>().number_of_samples();
            const auto packetEnd = packet.startTime() + (n - 1)*samplingPeriod;
            REQUIRE(packet.startTime() <= window.second);
            REQUIRE(packetEnd >= window.first);
        }
        // Whole records come back so the window is covered
        REQUIRE(extraction->packets.front().startTime() <= window.first);
    }

    SECTION("a window outside the data is no data")
    {
        const TimeWindow window{endTime + std::chrono::hours{1},
                                endTime + std::chrono::hours{2}};
        const auto extraction
            = Packet::extract(payload,
                              makeSelection("UU", "CTU", "01", "HHZ", window));
        REQUIRE_FALSE(extraction.has_value());
        REQUIRE(extraction.error() == Packet::ExtractError::NoData);
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Packet bad input",
          "[miniseed][packet]")
{
    const auto selection = makeSelection("UU", "CTU", "01", "HHZ");

    SECTION("empty payload")
    {
        const auto extraction = Packet::extract("", selection);
        REQUIRE_FALSE(extraction.has_value());
        REQUIRE(extraction.error() == Packet::ExtractError::NoData);
    }

    SECTION("garbage payload")
    {
        std::string garbage;
        for (int i = 0; i < 100; ++i){garbage.append("this is not miniSEED ");}
        const auto extraction = Packet::extract(garbage, selection);
        REQUIRE_FALSE(extraction.has_value());
        REQUIRE(extraction.error() == Packet::ExtractError::MiniSEEDError);
    }

    SECTION("incomplete selection")
    {
        Selection incomplete;
        incomplete.setNetwork("UU");
        incomplete.setStation("CTU");
        const auto extraction
            = Packet::extract(readFile(dataDirectory/"uuThreeStations.mseed"),
                              incomplete);
        REQUIRE_FALSE(extraction.has_value());
        REQUIRE(extraction.error() == Packet::ExtractError::InvalidSelection);
    }

    SECTION("truncated payload is flagged and keeps the complete records")
    {
        // Records are grouped by stream so only the last stream is cut short.
        // Every extraction sees the truncation; the caller attributes it to
        // the stream whose data stops short of the requested end time.
        auto payload = readFile(dataDirectory/"uuThreeStations.mseed");
        payload.resize(payload.size() - 100);
        int nComplete{0};
        int nShort{0};
        for (const auto &[station, channel] :
             std::vector<std::pair<std::string, std::string>>
             {{"CWU", "EHZ"}, {"CTU", "HHZ"}, {"BMUT", "HHZ"}})
        {
            CAPTURE(station);
            const auto extraction
                = Packet::extract(payload,
                                  makeSelection("UU", station, "01", channel));
            REQUIRE(extraction.has_value());
            REQUIRE(extraction->payloadTruncated);
            int64_t streamSamples{0};
            for (const auto &packet : extraction->packets)
            {
                streamSamples = streamSamples
                              + packet.toMessage<UAPI::Packet>().number_of_samples();
            }
            const auto &last = extraction->packets.back();
            const auto lastEnd
                = last.startTime()
                + (last.toMessage<UAPI::Packet>().number_of_samples() - 1)
                 *samplingPeriod;
            if (streamSamples == expectedSamples)
            {
                REQUIRE(lastEnd == endTime);
                nComplete = nComplete + 1;
            }
            else
            {
                REQUIRE(streamSamples < expectedSamples);
                REQUIRE(lastEnd < endTime);
                nShort = nShort + 1;
            }
        }
        REQUIRE(nComplete == 2);
        REQUIRE(nShort == 1);
    }

    SECTION("a stream whose only record is truncated")
    {
        // Nothing usable survives but the caller must still learn that the
        // payload was cut rather than that the stream has no data
        auto payload = packMiniSEED(std::vector<int32_t>{1, 2, 3},
                                    'i', DE_INT32, 100);
        payload.resize(payload.size()/2);
        const auto extraction
            = Packet::extract(payload,
                              makeSelection("UU", "CTU", "01", "HHZ",
                                            std::nullopt));
        REQUIRE_FALSE(extraction.has_value());
        REQUIRE(extraction.error() == Packet::ExtractError::TruncatedRecord);
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Packet sample types",
          "[miniseed][packet]")
{
    const auto selection = makeSelection("UU", "CTU", "01", "HHZ", std::nullopt);

    SECTION("int32")
    {
        const std::vector<int32_t> samples{0, 1, -1, 2147483647, -2147483647 - 1, 42};
        const auto extraction
            = Packet::extract(packMiniSEED(samples, 'i', DE_INT32, 100),
                              selection);
        REQUIRE(extraction.has_value());
        REQUIRE(extraction->packets.size() == 1);
        const auto message = extraction->packets.front().toMessage<UAPI::Packet>();
        REQUIRE(message.data_type() == UAPI::DataType::DATA_TYPE_INTEGER_32);
        REQUIRE(decode<int32_t>(message.data()) == samples);
    }

    SECTION("float32")
    {
        const std::vector<float> samples{0.0F, 1.5F, -2.25F, 3.0e10F, -1.0e-10F};
        const auto extraction
            = Packet::extract(packMiniSEED(samples, 'f', DE_FLOAT32, 40),
                              selection);
        REQUIRE(extraction.has_value());
        REQUIRE(extraction->packets.front().dataType() == Packet::DataType::Float32);
        REQUIRE(extraction->packets.front().samplingRate() == 40);
        const auto message = extraction->packets.front().toMessage<UAPI::Packet>();
        REQUIRE(message.data_type() == UAPI::DataType::DATA_TYPE_FLOAT_32);
        REQUIRE(message.number_of_samples() == samples.size());
        REQUIRE(decode<float>(message.data()) == samples);
    }

    SECTION("float64")
    {
        const std::vector<double> samples{0.0, 1.0/3.0, -2.5e300, 6.02214076e23};
        const auto extraction
            = Packet::extract(packMiniSEED(samples, 'd', DE_FLOAT64, 1),
                              selection);
        REQUIRE(extraction.has_value());
        REQUIRE(extraction->packets.front().dataType() == Packet::DataType::Float64);
        const auto message = extraction->packets.front().toMessage<UAPI::Packet>();
        REQUIRE(message.data_type() == UAPI::DataType::DATA_TYPE_FLOAT_64);
        REQUIRE(decode<double>(message.data()) == samples);
    }

    SECTION("text")
    {
        const std::string text{"UU.CTU.01.HHZ station log: GPS lock regained"};
        const std::vector<char> samples{text.begin(), text.end()};
        const auto extraction
            = Packet::extract(packMiniSEED(samples, 't', DE_TEXT, 0),
                              selection);
        REQUIRE(extraction.has_value());
        REQUIRE(extraction->packets.front().dataType() == Packet::DataType::Text);
        const auto message = extraction->packets.front().toMessage<UAPI::Packet>();
        REQUIRE(message.data_type() == UAPI::DataType::DATA_TYPE_TEXT);
        REQUIRE(message.number_of_samples() == text.size());
        REQUIRE(message.data() == text);
    }

    SECTION("a different SID in the payload is no data")
    {
        const auto extraction
            = Packet::extract(packMiniSEED(std::vector<int32_t>{1, 2, 3},
                                           'i', DE_INT32, 100),
                              makeSelection("UU", "CTU", "01", "HHN",
                                            std::nullopt));
        REQUIRE_FALSE(extraction.has_value());
        REQUIRE(extraction.error() == Packet::ExtractError::NoData);
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Packet messages and copies",
          "[miniseed][packet]")
{
    const auto extraction
        = Packet::extract(readFile(dataDirectory/"uuThreeStations.mseed"),
                          makeSelection("UU", "BMUT", "01", "HHZ"));
    REQUIRE(extraction.has_value());
    const auto reference = extraction->packets.front().toMessage<UAPI::Packet>();
    REQUIRE(toNanoseconds(reference) == startTime);

    SECTION("moveToMessage matches toMessage")
    {
        auto packet = extraction->packets.front();
        const auto moved = packet.moveToMessage<UAPI::Packet>();
        REQUIRE(moved.SerializeAsString() == reference.SerializeAsString());
    }

    SECTION("copy constructor and assignment")
    {
        const Packet copy{extraction->packets.front()}; // NOLINT(performance-unnecessary-copy-initialization)
        REQUIRE(copy.toMessage<UAPI::Packet>().SerializeAsString()
             == reference.SerializeAsString());
        Packet assigned{extraction->packets.back()};
        assigned = extraction->packets.front();
        REQUIRE(assigned.toMessage<UAPI::Packet>().SerializeAsString()
             == reference.SerializeAsString());
    }

    SECTION("move constructor and assignment")
    {
        auto source = extraction->packets.front();
        const Packet moved{std::move(source)};
        REQUIRE(moved.toMessage<UAPI::Packet>().SerializeAsString()
             == reference.SerializeAsString());
        Packet assigned{extraction->packets.back()};
        assigned = extraction->packets.front();
        Packet target{extraction->packets.back()};
        target = std::move(assigned);
        REQUIRE(target.toMessage<UAPI::Packet>().SerializeAsString()
             == reference.SerializeAsString());
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::MiniSEED::Packet isComplete",
          "[miniseed][packet][isComplete]")
{
    const auto threeStations = readFile(dataDirectory/"uuThreeStations.mseed");

    SECTION("whole payloads")
    {
        // miniSEED 2 from EarthScope and miniSEED 3 from libmseed
        REQUIRE(Packet::isComplete(threeStations));
        REQUIRE(Packet::isComplete(readFile(dataDirectory/"uuMissingChannel.mseed")));
        REQUIRE(Packet::isComplete(packMiniSEED(std::vector<int32_t>{1, 2, 3},
                                                'i', DE_INT32, 100)));
    }

    SECTION("a payload cut inside its last record")
    {
        auto payload = threeStations;
        payload.resize(payload.size() - 100);
        REQUIRE_FALSE(Packet::isComplete(payload));
    }

    SECTION("a tail too short to be a record")
    {
        auto payload = threeStations;
        payload.append(threeStations.substr(0, MINRECLEN - 1));
        REQUIRE_FALSE(Packet::isComplete(payload));
    }

    SECTION("a payload cut on a record boundary is complete")
    {
        // Records here are 512 bytes; losing whole records can't be seen
        REQUIRE(threeStations.size() % 512 == 0);
        REQUIRE(Packet::isComplete(threeStations.substr(0, 512)));
    }

    SECTION("empty and garbage payloads")
    {
        REQUIRE_FALSE(Packet::isComplete(std::string {}));
        REQUIRE_FALSE(Packet::isComplete(std::string(1024, 'x')));
        auto payload = threeStations;
        payload.append(std::string(512, 'x'));
        REQUIRE_FALSE(Packet::isComplete(payload));
    }

    SECTION("a miniSEED 3 record with a bad CRC")
    {
        auto payload = packMiniSEED(std::vector<int32_t>{1, 2, 3},
                                    'i', DE_INT32, 100);
        payload.back() = static_cast<char> (payload.back() ^ 0x01);
        REQUIRE_FALSE(Packet::isComplete(payload));
    }
}
