#include <fstream>

#include "Configuration.hpp"

/**
 * List of all supported configuration options.
 */
std::list<ConfigurationOption*> Configuration::configurationOptions = {
    &Configuration::audioEnabled,
    &Configuration::audioFrequency,
    &Configuration::frameRate,
    &Configuration::paletteFileName,
    &Configuration::renderScale,
    &Configuration::romFileName,
    &Configuration::scanlinesEnabled,
    &Configuration::vsyncEnabled,
    &Configuration::volume,
    &Configuration::audioDriver,
    &Configuration::fullscreen,
    &Configuration::modernEnabled
};

/**
 * Whether audio is enabled or not.
 */
BasicConfigurationOption<bool> Configuration::audioEnabled(
    "audio.enabled", true
);

/**
 * Audio frequency, in Hz
 */
BasicConfigurationOption<int> Configuration::audioFrequency(
    "audio.frequency", 48000
);

/**
 * Frame rate (per second).
 */
BasicConfigurationOption<int> Configuration::frameRate(
    "game.frame_rate", 60
);

/**
 * The filename for a custom palette to use for rendering.
 */
BasicConfigurationOption<std::string> Configuration::paletteFileName(
    "video.palette_file", ""
);

/**
 * Scaling factor for rendering.
 */
BasicConfigurationOption<int> Configuration::renderScale(
    "video.scale", 3
);

/**
 * Filename for the SMB ROM image.
 */
BasicConfigurationOption<std::string> Configuration::romFileName(
    "game.rom_file", "Super Mario Bros. (JU) (PRG0) [!].nes"
);

/**
 * Whether scanlines are enabled or not.
 */
BasicConfigurationOption<bool> Configuration::scanlinesEnabled(
    "video.scanlines", true
);

/**
 * Whether vsync is enabled for video.
 */
BasicConfigurationOption<bool> Configuration::vsyncEnabled(
    "video.vsync", true
);

/**
 * Master volume, 0-100.
 */
BasicConfigurationOption<int> Configuration::volume(
    "audio.volume", 100
);

/**
 * Preferred audio driver: directsound, winmm or wasapi.
 */
BasicConfigurationOption<std::string> Configuration::audioDriver(
    "audio.driver", "directsound"
);

/**
 * Whether to start in fullscreen.
 */
BasicConfigurationOption<bool> Configuration::fullscreen(
    "video.fullscreen", false
);

/**
 * Whether the satirical "Modern Experience" mode is on.
 */
BasicConfigurationOption<bool> Configuration::modernEnabled(
    "modern.enabled", true
);

ConfigurationOption::ConfigurationOption(
    const std::string& path) :
    path(path)
{
}

const std::string& ConfigurationOption::getPath() const
{
    return path;
}

void Configuration::initializeFromText(const std::string& text)
{
    try
    {
        std::istringstream stream(text);
        boost::property_tree::ptree propertyTree;
        boost::property_tree::ini_parser::read_ini(stream, propertyTree);
        for (auto option : configurationOptions)
        {
            try
            {
                option->initializeValue(propertyTree);
            }
            catch (...)
            {
                // a bad value for one option keeps that option's default
            }
        }
    }
    catch (...)
    {
        // unreadable file: keep the defaults
    }
}

void Configuration::initialize(const std::string& fileName)
{
    // Check that the configuration file exists.
    // If it does not exist, we will fall back to default values.
    //
    std::ifstream configFile(fileName.c_str());

    if (configFile.good())
    {
        // Load the configuration file into a property tree to parse it
        //
        boost::property_tree::ptree propertyTree;
        boost::property_tree::ini_parser::read_ini(configFile, propertyTree);

        // Try to load the value for all known config options
        //
        for (auto option : configurationOptions)
        {
            option->initializeValue(propertyTree);
        }
    }
}

bool Configuration::getAudioEnabled()
{
    return audioEnabled.getValue();
}

int Configuration::getAudioFrequency()
{
    return audioFrequency.getValue();
}

int Configuration::getFrameRate()
{
    return frameRate.getValue();
}

const std::string& Configuration::getPaletteFileName()
{
    return paletteFileName.getValue();
}

int Configuration::getRenderScale()
{
    return renderScale.getValue();
}

const std::string& Configuration::getRomFileName()
{
    return romFileName.getValue();
}

bool Configuration::getScanlinesEnabled()
{
    return scanlinesEnabled.getValue();
}

bool Configuration::getVsyncEnabled()
{
    return vsyncEnabled.getValue();
}

int Configuration::getVolume()
{
    return volume.getValue();
}

const std::string& Configuration::getAudioDriver()
{
    return audioDriver.getValue();
}

bool Configuration::getFullscreen()
{
    return fullscreen.getValue();
}

bool Configuration::getModernEnabled()
{
    return modernEnabled.getValue();
}

void Configuration::setRomFileName(const std::string& fileName)
{
    romFileName.setValue(fileName);
}
