#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <stdlib.h> // setenv
#include <spdlog/spdlog.h>
#include <spdlog/logger.h>
#include <spdlog/sinks/stdout_color_sinks.h> //NOLINT
#include "uEarthscopeDataselectAmbassador/curlGlobal.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClient.hpp"
#include "uEarthscopeDataselectAmbassador/metricsSingleton.hpp"
#include "uEarthscopeDataselectAmbassador/version.hpp"
#include "grpcServer/parseCommandLineOptions.hpp"
#include "grpcServer/programOptions.hpp"
#include "grpcServer/dataService.hpp"
#include "utilities/logger.hpp"

class Server
{
public:

};


int main(int argc, char *argv[])
{
    using namespace UEarthscopeDataselectAmbassador;
    const CURLGlobal curlGlobal;
    Metrics::initializeMetricsSingleton();
    //NOLINTNEXTLINE(misc-include-cleaner)
    auto consoleLogger = spdlog::stdout_color_st("console");
    SPDLOG_LOGGER_INFO(consoleLogger,
                       "Running version {} of {}",
                       Version::getVersionWithTag(),
                       APPLICATION_NAME);

    // Parse the command line arguments
    std::filesystem::path iniFile;
    try
    {
        auto [iniFileName, isHelp] = ::parseCommandLineOptions(argc, argv);
        if (isHelp){return EXIT_SUCCESS;}
        if (iniFileName.empty())
        {
            throw std::runtime_error("No initialization file specified");
        }
        iniFile = iniFileName;
    }
    catch (const std::exception &e)
    {
        SPDLOG_LOGGER_CRITICAL(consoleLogger,
                               "Failed to read command line options because {}",
                               std::string {e.what()});
        return EXIT_FAILURE;
    }

    // Parse the ini file
    ::ProgramOptions programOptions;
    try
    {
        programOptions.parseInitializationFile(iniFile);
    }
    catch (const std::exception &e) 
    {
        SPDLOG_LOGGER_CRITICAL(consoleLogger,
                               "Failed to read program options because {}",
                               std::string {e.what()});
        return EXIT_FAILURE;
    }
    if (getenv("OTEL_SERVICE_NAME") == nullptr)
    {
        constexpr int overwrite{1};
        setenv("OTEL_SERVICE_NAME",
               programOptions.applicationName.c_str(),
               overwrite);
    }

    // Create the logger
    auto logger
        = UEarthscopeDataselectAmbassador::Logger::initialize(
            programOptions);
    if (logger == nullptr)
    {
        SPDLOG_LOGGER_CRITICAL(consoleLogger,
                               "Failed to create application logger");
        return EXIT_FAILURE;
    }

    // Create the client
    auto earthscopeClient
        = std::make_shared<EarthscopeClient>
          (
              programOptions.earthscopeClientOptions,
              curlGlobal,
              logger
          );

    return EXIT_SUCCESS;
}
