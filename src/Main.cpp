// Main.cpp - SuperMarioBros-C frontend.
//
// Based on the original frontend by Mitchell Sternke, with these changes:
//  * the ROM is found at run time (given on the command line / dropped on the exe, appended
//    to the exe, remembered, next to the exe, or picked in a file dialog)
//  * in-game settings menu (TAB / F1, or the SETTINGS entry on the title screen)
//  * audio: new APU + ring buffer, Windows audio driver selection (DirectSound default)
//  * window icon from icon.png, fullscreen toggle, renderer fallbacks, drift-free frame pacing
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <cstdarg>
#include <string>
#include <deque>
#include <vector>
#include <iostream>

#include <SDL2/SDL.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#include "stb_image.h"

#include "Emulation/APU.hpp"
#include "Emulation/Controller.hpp"
#include "SMB/SMBEngine.hpp"
#include "Util/Video.hpp"

#include "Configuration.hpp"
#include "Constants.hpp"
#include "Platform.hpp"
#include "Rom.hpp"
#define STB_TRUETYPE_IMPLEMENTATION
#include "Modern.hpp"
#include "SettingsMenu.hpp"

uint8_t* romImage;   // used by Util/Video.cpp
static std::vector<uint8_t> gRomData;
static std::string gRomSource;

static SDL_Window* window = nullptr;
static SDL_Renderer* renderer = nullptr;
static SDL_Texture* texture = nullptr;
static SDL_Texture* scanlineTexture = nullptr;
static SMBEngine* smbEngine = nullptr;

static uint32_t renderBuffer[RENDER_WIDTH * RENDER_HEIGHT];    // exactly what the game drew
static uint32_t displayBuffer[RENDER_WIDTH * RENDER_HEIGHT];   // renderBuffer + title menu entry
static uint32_t frozenBuffer[RENDER_WIDTH * RENDER_HEIGHT];    // frame behind the settings menu
static uint32_t menuBuffer[RENDER_WIDTH * RENDER_HEIGHT];

static modern::Modern gModern;
static bool gModernOn = true;
static bool gModalPause = false;
static SDL_Texture* textureLinear = nullptr;   // smooth scaling for the "AI upscale" look
struct Voice { const sfx::Buf* buf; size_t pos; float gain; };
static std::vector<Voice> gVoices;
static sfx::Buf gSfxBufs[sfx::SFX_COUNT + 1];
static int gSfxRate = 0;
static int gAudioFreq = 48000;
struct Snapshot { int stamp; std::vector<uint8_t> data; };
static std::deque<Snapshot> gSnapshots;
static int gPendingCoins = 0;   // reward coins, given one per frame (the game's video buffer is small)
static SDL_Texture* overlayTex = nullptr;
static int overlayW = 0, overlayH = 0;
static smbmenu::Menu gMenu;
static smbmenu::Settings gApplied;
static bool gMenuOpen = false;
static bool gAudioSystem = false;
static SDL_AudioDeviceID gAudioDev = 0;
static double baseFps = 60.0;

static std::string gExePath;
static std::string gExeDir;
static std::string gDataDir;
static std::string gConfigPath;
static FILE* gLog = nullptr;

//---------------------------------------------------------------------
// Logging and messages
//---------------------------------------------------------------------

static void logf(const char* format, ...)
{
    if (gLog == nullptr)
    {
        return;
    }
    va_list args;
    va_start(args, format);
    vfprintf(gLog, format, args);
    va_end(args);
    fputc('\n', gLog);
    fflush(gLog);
}

static void showMessage(Uint32 flags, const std::string& text)
{
    SDL_ShowSimpleMessageBox(flags, APP_TITLE, text.c_str(), window);
}

//---------------------------------------------------------------------
// Paths, configuration
//---------------------------------------------------------------------

static void resolvePaths()
{
    gExePath = platform::exePath();
    gExeDir = platform::dirName(gExePath);
    gDataDir = platform::appDataDir();

    // Settings live next to the exe if possible (portable), otherwise in %APPDATA%.
    std::string beside = platform::joinPath(gExeDir, CONFIG_FILE_NAME);
    std::string inData = gDataDir.empty() ? std::string() : platform::joinPath(gDataDir, CONFIG_FILE_NAME);
    if (platform::fileExists(beside))
    {
        gConfigPath = beside;
    }
    else if (!inData.empty() && platform::fileExists(inData))
    {
        gConfigPath = inData;
    }
    else if (platform::canWriteDir(gExeDir) || inData.empty())
    {
        gConfigPath = beside;
    }
    else
    {
        gConfigPath = inData;
    }

    // Log file for troubleshooting
    std::string logDir = !gDataDir.empty() ? gDataDir : gExeDir;
    platform::makeDir(logDir);
    gLog = platform::openFile(platform::joinPath(logDir, "smb_log.txt"), "wb");
    logf("Super Mario Bros. frontend starting");
    logf("exe: %s", gExePath.c_str());
    logf("config: %s", gConfigPath.c_str());
}

static smbmenu::Settings settingsFromConfig()
{
    smbmenu::Settings s;
    int scale = Configuration::getRenderScale();
    s.scale = scale < 1 ? 1 : (scale > 6 ? 6 : scale);
    s.fullscreen = Configuration::getFullscreen();
    s.scanlines = Configuration::getScanlinesEnabled();
    s.vsync = Configuration::getVsyncEnabled();
    s.sound = Configuration::getAudioEnabled();
    int v = Configuration::getVolume();
    s.volume = v < 0 ? 0 : (v > 100 ? 100 : v);
    s.modern = Configuration::getModernEnabled();
    s.audioDriver = 0;
    for (int i = 0; i < smbmenu::AUDIO_DRIVER_COUNT; i++)
    {
        if (platform::lower(Configuration::getAudioDriver()) == smbmenu::audioDriverSdlName(i))
        {
            s.audioDriver = i;
        }
    }
    return s;
}

static bool saveConfigFile(const smbmenu::Settings& s)
{
    std::string text;
    text += "; Super Mario Bros. settings (written by the in-game menu)\n";
    text += "[audio]\n";
    text += std::string("enabled = ") + (s.sound ? "1" : "0") + "\n";
    text += "frequency = " + std::to_string(Configuration::getAudioFrequency()) + "\n";
    text += "volume = " + std::to_string(s.volume) + "\n";
    text += std::string("driver = ") + smbmenu::audioDriverSdlName(s.audioDriver) + "\n";
    text += "[modern]\n";
    text += std::string("enabled = ") + (s.modern ? "1" : "0") + "\n";
    text += "[game]\n";
    text += "frame_rate = " + std::to_string(Configuration::getFrameRate()) + "\n";
    text += "rom_file = " + Configuration::getRomFileName() + "\n";
    text += "[video]\n";
    text += "palette_file = " + Configuration::getPaletteFileName() + "\n";
    text += "scale = " + std::to_string(s.scale) + "\n";
    text += std::string("scanlines = ") + (s.scanlines ? "1" : "0") + "\n";
    text += std::string("vsync = ") + (s.vsync ? "1" : "0") + "\n";
    text += std::string("fullscreen = ") + (s.fullscreen ? "1" : "0") + "\n";

    platform::makeDir(platform::dirName(gConfigPath));
    bool ok = platform::writeFile(gConfigPath, text.data(), text.size());
    logf("saved settings to %s: %s", gConfigPath.c_str(), ok ? "ok" : "FAILED");
    return ok;
}

//---------------------------------------------------------------------
// ROM
//---------------------------------------------------------------------

static bool tryRomFile(const std::string& path, std::vector<uint8_t>& out, std::string& why)
{
    if (!platform::readFile(path, out, rom::MAX_SIZE))
    {
        why = "The file could not be read.";
        return false;
    }
    return rom::validate(out, why);
}

/**
 * Find the ROM: command line / dropped file, ROM appended to this exe, the path from the
 * settings, any .nes next to the exe, and finally a file dialog.
 */
static bool findRom(int argc, char** argv)
{
    std::string why;
    std::vector<uint8_t> data;

    // 1. a ROM given on the command line (e.g. dropped onto the exe)
    if (argc > 1 && argv[1] != nullptr && argv[1][0] != 0)
    {
        if (tryRomFile(argv[1], data, why))
        {
            gRomData = data;
            gRomSource = argv[1];
            Configuration::setRomFileName(gRomSource);
            return true;
        }
        showMessage(SDL_MESSAGEBOX_ERROR, std::string("The file you gave cannot be used:\n") + argv[1] + "\n\n" + why);
    }

    // 2. a ROM appended to this exe (see "SAVE EXE WITH ROM" in the settings menu)
    {
        std::vector<uint8_t> self;
        std::vector<uint8_t> embedded;
        if (platform::readFile(gExePath, self) && rom::extractEmbedded(self, embedded) && rom::validate(embedded, why))
        {
            gRomData = embedded;
            gRomSource = "(built into this exe)";
            return true;
        }
    }

    // 3. the path from the settings file
    const std::string configured = Configuration::getRomFileName();
    if (!configured.empty())
    {
        std::vector<std::string> candidates;
        if (platform::isAbsolute(configured))
        {
            candidates.push_back(configured);
        }
        else
        {
            candidates.push_back(platform::joinPath(gExeDir, configured));
            candidates.push_back(configured);
        }
        for (size_t i = 0; i < candidates.size(); i++)
        {
            if (tryRomFile(candidates[i], data, why))
            {
                gRomData = data;
                gRomSource = candidates[i];
                return true;
            }
        }
    }

    // 4. any valid .nes file next to the exe, in the current folder, or in the data folder
    std::vector<std::string> folders;
    folders.push_back(gExeDir);
    folders.push_back(".");
    if (!gDataDir.empty())
    {
        folders.push_back(gDataDir);
    }
    for (size_t f = 0; f < folders.size(); f++)
    {
        std::vector<std::string> names = platform::listFiles(folders[f], ".nes");
        for (size_t i = 0; i < names.size(); i++)
        {
            std::string path = platform::joinPath(folders[f], names[i]);
            if (tryRomFile(path, data, why))
            {
                gRomData = data;
                gRomSource = path;
                Configuration::setRomFileName(path);
                return true;
            }
        }
    }

    // 5. ask the user
    showMessage(SDL_MESSAGEBOX_INFORMATION,
        "This program needs your own copy of the Super Mario Bros. (NES) ROM file (.nes).\n\n"
        "Choose it in the next window. The location is remembered, so you only do this once.\n"
        "(Tip: put the .nes file in the same folder as this program, or drop it onto the exe.)");
    for (;;)
    {
        std::string picked = platform::openRomDialog(gExeDir);
        if (picked.empty())
        {
            return false;   // cancelled
        }
        if (tryRomFile(picked, data, why))
        {
            gRomData = data;
            gRomSource = picked;
            Configuration::setRomFileName(picked);
            return true;
        }
        showMessage(SDL_MESSAGEBOX_ERROR, std::string("That file cannot be used:\n") + picked + "\n\n" + why + "\n\nPlease choose another file.");
    }
}

/**
 * Save a copy of this program with the ROM attached, so that it runs on its own.
 */
static void exportStandalone()
{
    if (gApplied.fullscreen)
    {
        gMenu.s.fullscreen = false;
        extern void applySettingsForward(smbmenu::Settings&);
        applySettingsForward(gMenu.s);
    }
    std::vector<uint8_t> self;
    if (!platform::readFile(gExePath, self))
    {
        showMessage(SDL_MESSAGEBOX_ERROR, "Could not read this program's own file.");
        return;
    }
    std::string target = platform::saveExeDialog(gExeDir, "SuperMarioBros_Standalone.exe");
    if (target.empty())
    {
        return;
    }
    if (platform::lower(target) == platform::lower(gExePath))
    {
        showMessage(SDL_MESSAGEBOX_ERROR, "Please choose a different file name than the program that is running.");
        return;
    }
    std::vector<uint8_t> out = rom::makeStandalone(self, gRomData);
    if (!platform::writeFile(target, out.data(), out.size()))
    {
        showMessage(SDL_MESSAGEBOX_ERROR, std::string("Could not write:\n") + target);
        return;
    }
    logf("exported standalone exe to %s", target.c_str());
    showMessage(SDL_MESSAGEBOX_INFORMATION,
        std::string("Saved:\n") + target + "\n\nThis copy contains your ROM and runs by itself. Keep it private - do not share it.");
}

//---------------------------------------------------------------------
// Audio
//---------------------------------------------------------------------

static void audioCallback(void* userdata, Uint8* stream, int len)
{
    (void)userdata;
    if (smbEngine != nullptr)
    {
        smbEngine->audioCallback(stream, len);
    }
    else
    {
        memset(stream, 0, (size_t)len);
    }

    // sound effects of the Modern Experience are mixed on top of the game's audio
    int16_t* out = reinterpret_cast<int16_t*>(stream);
    const size_t n = (size_t)len / sizeof(int16_t);
    for (size_t v = 0; v < gVoices.size();)
    {
        Voice& vo = gVoices[v];
        const size_t left = vo.buf->size() - vo.pos;
        const size_t m = left < n ? left : n;
        for (size_t i = 0; i < m; i++)
        {
            int s = out[i] + (int)((*vo.buf)[vo.pos + i] * vo.gain);
            out[i] = (int16_t)(s > 32767 ? 32767 : (s < -32768 ? -32768 : s));
        }
        vo.pos += m;
        if (vo.pos >= vo.buf->size()) gVoices.erase(gVoices.begin() + (long)v); else v++;
    }
}

static void playSfx(int mask)
{
    if (gAudioDev == 0 || mask == 0 || !gMenu.s.sound || gMenuOpen)
    {
        return;
    }
    SDL_LockAudioDevice(gAudioDev);
    if (gSfxRate != gAudioFreq)
    {
        for (int i = 0; i <= sfx::SFX_COUNT; i++) gSfxBufs[i].clear();
        gVoices.clear();
        gSfxRate = gAudioFreq;
    }
    const float v = (float)gMenu.s.volume / 100.0f;
    for (int bit = 0; bit < sfx::SFX_COUNT; bit++)
    {
        const int flag = 1 << bit;
        if (!(mask & flag)) continue;
        if (gSfxBufs[bit].empty()) gSfxBufs[bit] = sfx::make(flag, gSfxRate);
        if (gVoices.size() < 8) gVoices.push_back({ &gSfxBufs[bit], 0, v * v * 0.8f });
    }
    SDL_UnlockAudioDevice(gAudioDev);
}

static void closeAudioDevice()
{
    if (gAudioDev != 0)
    {
        SDL_CloseAudioDevice(gAudioDev);
        gAudioDev = 0;
    }
}

static bool openAudioDevice()
{
    if (gAudioDev != 0)
    {
        return true;
    }
    if (!gAudioSystem)
    {
        return false;
    }
    SDL_AudioSpec want;
    SDL_AudioSpec have;
    SDL_zero(want);
    SDL_zero(have);
    want.freq = Configuration::getAudioFrequency();
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = 1024;
    want.callback = audioCallback;
    want.userdata = nullptr;

    // allowed_changes = 0: SDL converts to whatever the device really wants, so the game
    // always gets the format it asked for (no pitch change if the device differs)
    gAudioDev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (gAudioDev == 0)
    {
        logf("SDL_OpenAudioDevice failed: %s", SDL_GetError());
        return false;
    }
    gAudioFreq = have.freq;
    logf("audio: driver=%s freq=%d samples=%d", SDL_GetCurrentAudioDriver(), have.freq, have.samples);
    return true;
}

static void updateAudioPause()
{
    if (gAudioDev != 0)
    {
        SDL_PauseAudioDevice(gAudioDev, (gMenuOpen || !gMenu.s.sound) ? 1 : 0);
    }
}

static bool initAudioSubsystem(const char* driverHint)
{
    if (driverHint != nullptr)
    {
        SDL_SetHint(SDL_HINT_AUDIODRIVER, driverHint);
    }
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
    {
        logf("audio init failed (%s): %s", driverHint != nullptr ? driverHint : "default", SDL_GetError());
        return false;
    }
    return true;
}

/**
 * Switch to another Windows audio driver (DirectSound, WinMM, WASAPI) while running.
 */
static bool switchAudioDriver(int newDriver, int oldDriver)
{
    const char* newName = smbmenu::audioDriverSdlName(newDriver);
    closeAudioDevice();
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    gAudioSystem = false;

    // OVERRIDE priority: wins over an SDL_AUDIODRIVER environment variable
    SDL_SetHintWithPriority(SDL_HINT_AUDIODRIVER, newName, SDL_HINT_OVERRIDE);
    bool ok = SDL_InitSubSystem(SDL_INIT_AUDIO) == 0;
    if (ok)
    {
        const char* current = SDL_GetCurrentAudioDriver();
        ok = current != nullptr && strcmp(current, newName) == 0;
        if (!ok)
        {
            logf("audio driver %s requested but %s is in use", newName, current != nullptr ? current : "none");
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
        }
    }
    else
    {
        logf("audio driver %s unavailable: %s", newName, SDL_GetError());
    }

    if (!ok)
    {
        // go back to the previous driver
        SDL_SetHintWithPriority(SDL_HINT_AUDIODRIVER, smbmenu::audioDriverSdlName(oldDriver), SDL_HINT_OVERRIDE);
        gAudioSystem = SDL_InitSubSystem(SDL_INIT_AUDIO) == 0;
        if (gAudioSystem)
        {
            openAudioDevice();
        }
        return false;
    }
    gAudioSystem = true;
    openAudioDevice();
    return true;
}

//---------------------------------------------------------------------
// Window, settings
//---------------------------------------------------------------------

static void loadWindowIconPng()
{
    // optional: icon.png next to the exe is used for the window / taskbar icon
    std::vector<uint8_t> file;
    if (!platform::readFile(platform::joinPath(gExeDir, "icon.png"), file, 8u * 1024u * 1024u))
    {
        return;
    }
    int w = 0, h = 0, comp = 0;
    unsigned char* pixels = stbi_load_from_memory(&file[0], (int)file.size(), &w, &h, &comp, 4);
    if (pixels == nullptr)
    {
        logf("icon.png could not be decoded");
        return;
    }
    SDL_Surface* icon = SDL_CreateRGBSurfaceWithFormatFrom(pixels, w, h, 32, w * 4, SDL_PIXELFORMAT_RGBA32);
    if (icon != nullptr)
    {
        SDL_SetWindowIcon(window, icon);
        SDL_FreeSurface(icon);
    }
    stbi_image_free(pixels);
}

static void applySettings(smbmenu::Settings& s)
{
    if (s.fullscreen != gApplied.fullscreen)
    {
        SDL_SetWindowFullscreen(window, s.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        SDL_ShowCursor(s.fullscreen ? SDL_DISABLE : SDL_ENABLE);
        if (!s.fullscreen)
        {
            SDL_SetWindowSize(window, RENDER_WIDTH * s.scale, RENDER_HEIGHT * s.scale);
        }
    }
    else if (s.scale != gApplied.scale && !s.fullscreen)
    {
        SDL_SetWindowSize(window, RENDER_WIDTH * s.scale, RENDER_HEIGHT * s.scale);
    }

    if (s.scanlines && scanlineTexture == nullptr)
    {
        scanlineTexture = generateScanlineTexture(renderer);
    }

    if (s.vsync != gApplied.vsync)
    {
        SDL_RenderSetVSync(renderer, s.vsync ? 1 : 0);
    }

    if (s.audioDriver != gApplied.audioDriver)
    {
        if (!switchAudioDriver(s.audioDriver, gApplied.audioDriver))
        {
            s.audioDriver = gApplied.audioDriver;   // not available: stay on the old driver
        }
    }
    if (s.sound && gAudioDev == 0)
    {
        openAudioDevice();
    }
    if (smbEngine != nullptr)
    {
        smbEngine->getAPU().setVolume(s.volume);
    }
    if (s.modern != gModernOn)
    {
        gModernOn = s.modern;
        if (!gModernOn)
        {
            gModern.resetAll();
            gPendingCoins = 0;
            gModalPause = false;
        }
    }
    gApplied = s;
    updateAudioPause();
}

// lets exportStandalone() (defined earlier) switch off fullscreen
void applySettingsForward(smbmenu::Settings& s)
{
    applySettings(s);
}

static bool initialize(int argc, char** argv)
{
    resolvePaths();

    // Load the configuration (settings file next to the exe, or in %APPDATA%)
    std::vector<uint8_t> confBytes;
    if (platform::readFile(gConfigPath, confBytes, 1024 * 1024))
    {
        Configuration::initializeFromText(std::string(confBytes.begin(), confBytes.end()));
    }
    baseFps = double(Configuration::getFrameRate());
    if (baseFps < 10.0 || baseFps > 1000.0)
    {
        baseFps = 60.0;
    }

    // Audio driver: DirectSound by default (best compatibility), or the saved choice.
    // An SDL_AUDIODRIVER environment variable set by the user still wins.
    const smbmenu::Settings fromConfig = settingsFromConfig();
    SDL_SetHint(SDL_HINT_AUDIODRIVER, smbmenu::audioDriverSdlName(fromConfig.audioDriver));

    if (SDL_Init(SDL_INIT_VIDEO) < 0)
    {
        logf("SDL_Init(video) failed: %s", SDL_GetError());
        showMessage(SDL_MESSAGEBOX_ERROR, std::string("Could not start the video system:\n") + SDL_GetError());
        return false;
    }

    // ROM
    if (!findRom(argc, argv))
    {
        logf("no ROM selected");
        return false;
    }
    logf("ROM: %s (%d bytes)", gRomSource.c_str(), (int)gRomData.size());
    romImage = new uint8_t[gRomData.size()];
    memcpy(romImage, &gRomData[0], gRomData.size());

    // Window
    window = SDL_CreateWindow(APP_TITLE,
        SDL_WINDOWPOS_UNDEFINED,
        SDL_WINDOWPOS_UNDEFINED,
        RENDER_WIDTH * fromConfig.scale,
        RENDER_HEIGHT * fromConfig.scale,
        0);
    if (window == nullptr)
    {
        logf("SDL_CreateWindow failed: %s", SDL_GetError());
        showMessage(SDL_MESSAGEBOX_ERROR, std::string("Could not create the window:\n") + SDL_GetError());
        return false;
    }
    loadWindowIconPng();

    // Renderer, with fallbacks: hardware + vsync, hardware, software
    const Uint32 vs = fromConfig.vsync ? SDL_RENDERER_PRESENTVSYNC : 0;
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | vs);
    if (renderer == nullptr)
    {
        logf("accelerated renderer failed: %s", SDL_GetError());
        renderer = SDL_CreateRenderer(window, -1, vs);
    }
    if (renderer == nullptr)
    {
        logf("default renderer failed: %s", SDL_GetError());
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (renderer == nullptr)
    {
        logf("software renderer failed: %s", SDL_GetError());
        showMessage(SDL_MESSAGEBOX_ERROR, std::string("Could not create a renderer:\n") + SDL_GetError());
        return false;
    }
    SDL_RendererInfo info;
    if (SDL_GetRendererInfo(renderer, &info) == 0)
    {
        logf("renderer: %s", info.name);
    }
    SDL_RenderSetLogicalSize(renderer, RENDER_WIDTH, RENDER_HEIGHT);

    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, RENDER_WIDTH, RENDER_HEIGHT);
    if (texture == nullptr)
    {
        logf("SDL_CreateTexture failed: %s", SDL_GetError());
        showMessage(SDL_MESSAGEBOX_ERROR, std::string("Could not create the screen texture:\n") + SDL_GetError());
        return false;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    textureLinear = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, RENDER_WIDTH, RENDER_HEIGHT);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    if (fromConfig.scanlines)
    {
        scanlineTexture = generateScanlineTexture(renderer);
    }

    // Custom palette, if configured
    if (!Configuration::getPaletteFileName().empty())
    {
        const uint32_t* palette = loadPalette(Configuration::getPaletteFileName());
        if (palette)
        {
            paletteRGB = palette;
        }
    }

    // Audio (the game still runs if this fails)
    gAudioSystem = initAudioSubsystem(nullptr);
    if (!gAudioSystem)
    {
        // preferred driver did not work: let SDL choose
        SDL_SetHint(SDL_HINT_AUDIODRIVER, nullptr);
        gAudioSystem = initAudioSubsystem(nullptr);
    }

    // Menu state starts from the configuration
    gMenu.s = fromConfig;
    const char* currentDriver = gAudioSystem ? SDL_GetCurrentAudioDriver() : nullptr;
    for (int i = 0; currentDriver != nullptr && i < smbmenu::AUDIO_DRIVER_COUNT; i++)
    {
        if (strcmp(currentDriver, smbmenu::audioDriverSdlName(i)) == 0)
        {
            gMenu.s.audioDriver = i;
        }
    }
    gModernOn = gMenu.s.modern;
    if (!gModern.init())
    {
        logf("modern font failed to load");
        gModernOn = false;
    }
    gApplied = gMenu.s;
    gApplied.fullscreen = false;   // the window starts windowed; applied below if configured
    gMenu.font.init(romImage + 16 + 16384 * 2);

    if (fromConfig.fullscreen)
    {
        SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN_DESKTOP);
        SDL_ShowCursor(SDL_DISABLE);
        gApplied.fullscreen = true;
    }
    return true;
}

static void shutdown()
{
    closeAudioDevice();
    smbEngine = nullptr;
    if (overlayTex != nullptr) SDL_DestroyTexture(overlayTex);
    if (textureLinear != nullptr) SDL_DestroyTexture(textureLinear);
    if (scanlineTexture != nullptr) SDL_DestroyTexture(scanlineTexture);
    if (texture != nullptr) SDL_DestroyTexture(texture);
    if (renderer != nullptr) SDL_DestroyRenderer(renderer);
    if (window != nullptr) SDL_DestroyWindow(window);
    SDL_Quit();
    if (gLog != nullptr)
    {
        logf("clean exit");
        fclose(gLog);
        gLog = nullptr;
    }
}

static void drawModernOverlay(bool showBars)
{
    int ow = 0, oh = 0;
    SDL_GetRendererOutputSize(renderer, &ow, &oh);
    if (ow <= 0 || oh <= 0)
    {
        return;
    }
    if (overlayTex == nullptr || ow != overlayW || oh != overlayH)
    {
        if (overlayTex != nullptr)
        {
            SDL_DestroyTexture(overlayTex);
        }
        overlayTex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, ow, oh);
        if (overlayTex == nullptr)
        {
            logf("overlay texture failed: %s", SDL_GetError());
            return;
        }
        SDL_SetTextureBlendMode(overlayTex, SDL_BLENDMODE_BLEND);
        overlayW = ow;
        overlayH = oh;
    }
    gModern.drawOverlay(ow, oh, RENDER_WIDTH, RENDER_HEIGHT, showBars);
    SDL_UpdateTexture(overlayTex, NULL, gModern.canvas.px.data(), ow * (int)sizeof(uint32_t));
    SDL_RenderSetLogicalSize(renderer, 0, 0);
    SDL_RenderCopy(renderer, overlayTex, NULL, NULL);
}



// Finds the game's own near-white text pixels in a band, paints them out, and reports where they were.
struct TextBand { int count = 0, x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1; };
static TextBand eraseWhiteText(uint32_t* f, int w, int h, int x0, int y0, int x1, int y1, uint32_t fill, bool cream = true)
{
    TextBand t;
    x0 = std::max(0, x0); x1 = std::min(w, x1); y0 = std::max(0, y0); y1 = std::min(h, y1);
    for (int y = y0; y < y1; y++)
    {
        for (int x = x0; x < x1; x++)
        {
            const uint32_t c = f[(size_t)y * w + x];
            const int r = (c >> 16) & 255, g = (c >> 8) & 255, bl = c & 255;
            if ((c & 0xFFFFFF) == (fill & 0xFFFFFF)) continue;
            const bool light = cream ? (r >= 0xD0 && g >= 0xA0 && bl >= 0x50) : (std::min(r, std::min(g, bl)) >= 0xC8);                    // white or cream text
            const bool dark = cream && r < 0x50 && g < 0x50 && bl < 0x50 && fill != 0xFF000000;   // its dark outline
            if (light) { t.count++; t.x0 = std::min(t.x0, x); t.x1 = std::max(t.x1, x); t.y0 = std::min(t.y0, y); t.y1 = std::max(t.y1, y); }
            if (light || dark) f[(size_t)y * w + x] = fill;
        }
    }
    return t;
}

// The title logo sways left and right and slowly breathes in and out.
static int gTitleSignBottom = 112;
static void wobbleTitleLogo(uint32_t* buf, int w, int h, int yOff)
{
    static unsigned t = 0;
    t++;
    // find the sign by its orange colour, instead of guessing where it is
    auto orange = [](uint32_t c)
    {
        const int r = (c >> 16) & 255, g = (c >> 8) & 255, bl = c & 255;
        return r >= 0x90 && r - g >= 0x50 && g >= bl && bl < 0x60;
    };
    std::vector<int> rowN((size_t)h, 0), colN((size_t)w, 0);
    const int searchEnd = std::min(h, 150);   // the orange ground bricks further down must not count
    for (int y = 0; y < searchEnd; y++)
        for (int x = 0; x < w; x++)
            if (orange(buf[(size_t)y * w + x])) { rowN[(size_t)y]++; colN[(size_t)x]++; }
    int oy0 = -1, oy1 = -1, ox0 = -1, ox1 = -1;
    for (int y = 0; y < searchEnd; y++)
    {
        if (rowN[(size_t)y] >= 12) { if (oy0 < 0) oy0 = y; oy1 = y; }
        else if (oy0 >= 0 && y > oy1 + 2) break;   // only the first block of orange: the sign itself, not the menu cursor below it
    }
    for (int x = 0; x < w; x++) if (colN[(size_t)x] >= 6) { if (ox0 < 0) ox0 = x; ox1 = x; }
    if (oy0 < 0 || ox0 < 0 || oy1 - oy0 < 20 || ox1 - ox0 < 60) return;
    const uint32_t sky = buf[(size_t)1 * w + 1];
    gTitleSignBottom = oy1;
    const int ry0 = std::max(0, oy0 - 9), ry1 = std::min(h, oy1 + 7), rx0 = std::max(0, ox0 - 10), rx1 = std::min(w, ox1 + 11);
    if (ry1 <= ry0) return;
    const int rw = rx1 - rx0, rh = ry1 - ry0;
    std::vector<uint32_t> src((size_t)rw * rh);
    for (int y = 0; y < rh; y++)
        for (int x = 0; x < rw; x++)
        {
            uint32_t c = buf[(size_t)(ry0 + y) * w + rx0 + x];
            // anything pure white above the sign is the status line, not part of the logo
            if (ry0 + y < oy0 - 1 && std::min((int)((c >> 16) & 255), std::min((int)((c >> 8) & 255), (int)(c & 255))) >= 0xC8) c = sky;
            if (ry0 + y > oy1 + 1) c = sky;   // below the sign: only room for it to tilt into (the copyright line is replaced separately)
            src[(size_t)y * rw + x] = c;
        }
    const double ang = 0.026 * std::sin(t * 0.021);
    const double zoom = 0.975 + 0.025 * std::sin(t * 0.0135 + 1.0);   // never larger than the original, so nothing is cut off
    const double cs = std::cos(ang), sn = std::sin(ang);
    const double cx = rw / 2.0, cy = rh / 2.0;
    for (int y = 0; y < rh; y++)
        for (int x = 0; x < rw; x++)
        {
            const double dx = (x - cx) / zoom, dy = (y - cy) / zoom;
            const double sx = cx + dx * cs + dy * sn, sy = cy - dx * sn + dy * cs;
            uint32_t out = sky;
            if (sx >= 0 && sy >= 0 && sx < rw - 1 && sy < rh - 1)
            {
                const int ix = (int)sx, iy = (int)sy;
                const int fx = (int)((sx - ix) * 256), fy = (int)((sy - iy) * 256);
                const uint32_t p00 = src[(size_t)iy * rw + ix], p10 = src[(size_t)iy * rw + ix + 1];
                const uint32_t p01 = src[(size_t)(iy + 1) * rw + ix], p11 = src[(size_t)(iy + 1) * rw + ix + 1];
                out = 0xFF000000;
                for (int s2 = 0; s2 <= 16; s2 += 8)
                {
                    const int a0 = (int)((p00 >> s2) & 255) * (256 - fx) + (int)((p10 >> s2) & 255) * fx;
                    const int a1 = (int)((p01 >> s2) & 255) * (256 - fx) + (int)((p11 >> s2) & 255) * fx;
                    out |= (uint32_t)(((a0 * (256 - fy) + a1 * fy) >> 16) & 255) << s2;
                }
            }
            buf[(size_t)(ry0 + y) * w + rx0 + x] = out;
        }
}

static void present(const uint32_t* buffer, bool overlay = false, bool showBars = true)
{
    // "AI upscaled" look: smooth scaling while the Modern Experience is on
    SDL_Texture* tex = (gModernOn && textureLinear != nullptr) ? textureLinear : texture;
    SDL_UpdateTexture(tex, NULL, buffer, sizeof(uint32_t) * RENDER_WIDTH);
    SDL_RenderClear(renderer);

    SDL_RenderSetLogicalSize(renderer, RENDER_WIDTH, RENDER_HEIGHT);
    SDL_RenderCopy(renderer, tex, NULL, NULL);

    if (gMenu.s.scanlines && scanlineTexture != nullptr)
    {
        SDL_RenderSetLogicalSize(renderer, RENDER_WIDTH * 3, RENDER_HEIGHT * 3);
        SDL_RenderCopy(renderer, scanlineTexture, NULL, NULL);
    }

    if (overlay && gModernOn)
    {
        drawModernOverlay(showBars);
    }

    SDL_RenderPresent(renderer);
}

//---------------------------------------------------------------------
// Modern Experience: rewards and revive, applied to the running game
//---------------------------------------------------------------------

static void processModernCommands(SMBEngine* engine)
{
    if (gModern.clearSnapshots())
    {
        gSnapshots.clear();
    }
    std::vector<modern::Cmd> cmds = gModern.takeCommands();
    if (cmds.empty())
    {
        return;
    }
    auto peek = [engine](int a) { return (int)engine->peekRam((uint16_t)a); };
    for (size_t k = 0; k < cmds.size(); k++)
    {
        const modern::Cmd& c = cmds[k];
        switch (c.type)
        {
        case modern::CMD_COIN:
            gPendingCoins += c.n;
            gModern.rewardEffect(modern::CMD_COIN);
            break;
        case modern::CMD_BRICK:
            engine->breakBrick(c.n >> 8, c.n & 255);
            break;
        case modern::CMD_SHRINK:
            engine->forceShrink();
            gModern.resync(peek);
            break;
        case modern::CMD_POWER:
            engine->givePowerUp();
            engine->pokeRam(0xfe, 0x20);          // power-up sound
            gModern.rewardEffect(modern::CMD_POWER);
            break;
        case modern::CMD_STAR:
            engine->pokeRam(0x079f, 0x23);        // star invincibility timer, as the game sets it
            engine->pokeRam(0xfb, 0x40);          // star music
            engine->pokeRam(0xfe, 0x20);
            gModern.rewardEffect(modern::CMD_STAR);
            break;
        case modern::CMD_LIFE:
        {
            const int lives = peek(0x075a);
            engine->pokeRam(0x075a, (uint8_t)(lives < 98 ? lives + 1 : lives));
            engine->pokeRam(0xfe, 0x40);          // 1-up sound
            gModern.rewardEffect(modern::CMD_LIFE);
            break;
        }
        case modern::CMD_REVIVE:
        {
            const int now = gModern.playFrameCount();
            const Snapshot* pick = nullptr;
            for (size_t i = gSnapshots.size(); i-- > 0;)
            {
                if (now - gSnapshots[i].stamp >= 75)
                {
                    pick = &gSnapshots[i];
                    break;
                }
            }
            if (pick == nullptr && !gSnapshots.empty())
            {
                pick = &gSnapshots.front();
            }
            if (pick == nullptr || !engine->loadState(pick->data))
            {
                gModern.reviveFailed();
                break;
            }
            const int stamp = pick->stamp;
            const int coins = gModern.deathCoinCount() - c.n;
            engine->pokeRam(0x075e, (uint8_t)(coins > 0 ? coins : 0));   // pay with your own coins
            {
                // a restore point can have been taken with almost no time left: top it up, or the time-up kills again at once
                const int tl = (engine->peekRam(0x07f8) % 10) * 100 + (engine->peekRam(0x07f9) % 10) * 10 + (engine->peekRam(0x07fa) % 10);
                if (tl < 150) { engine->pokeRam(0x07f8, 1); engine->pokeRam(0x07f9, 5); engine->pokeRam(0x07fa, 0); }
            }
            engine->pokeRam(0x079e, 0xff);                                // a few seconds of invincibility
            // nothing that could kill on the spot may stay next to the respawn point
            {
                const int px = engine->peekRam(0x6d) * 256 + engine->peekRam(0x86);
                for (int i = 0; i < 6; i++)
                {
                    if (!engine->peekRam((uint16_t)(0x0f + i))) continue;
                    const int ex = engine->peekRam((uint16_t)(0x6e + i)) * 256 + engine->peekRam((uint16_t)(0x87 + i));
                    if (std::abs(ex - px) < 96) engine->pokeRam((uint16_t)(0x0f + i), 0);
                }
            }
            while (!gSnapshots.empty() && gSnapshots.back().stamp > stamp)
            {
                gSnapshots.pop_back();
            }
            gModern.afterRevive();
            break;
        }
        default:
            break;
        }
    }
    gModern.resync(peek);
}

//---------------------------------------------------------------------
// Main loop
//---------------------------------------------------------------------

static void mainLoop()
{
    SMBEngine* engine = new SMBEngine(romImage);
    engine->reset();
    engine->getAPU().setVolume(gMenu.s.volume);
    smbEngine = engine;

    // a scratch copy of the game, used to look up where the level's flagpole is
    SMBEngine* probe = new SMBEngine(romImage);
    probe->reset();
    std::vector<uint8_t> probeState;
    int goalKey = -1;
    gModern.pokeFn = [engine](int a, int v) { engine->pokeRam((uint16_t)a, (uint8_t)v); };

    if (gAudioSystem)
    {
        if (gMenu.s.sound)
        {
            openAudioDevice();
        }
        updateAudioPause();
    }

    bool running = true;

    Uint8 prevKeys[SDL_NUM_SCANCODES];
    memset(prevKeys, 0, sizeof prevKeys);

    bool suppress = false;         // swallow input after a pop-up closes (so Enter does not also pause the game)
    memset(displayBuffer, 0, sizeof displayBuffer);
    gModern.setSeed((uint32_t)SDL_GetTicks() * 2654435761u + 12345u);
    if (gModernOn)
    {
        gModern.startSequence();
    }
    bool onSettingsItem = false;   // title screen: "SETTINGS" entry is selected
    bool selectBlocked = false;
    int titleShiftHint = 0;
    uint32_t titleTextColor = 0;   // sampled once from the game's own menu text
    const int yOff = (240 - RENDER_HEIGHT) / 2;

    // Frame pacing: absolute schedule from a high-resolution clock (no drift, no rounding)
    const double clockFreq = (double)SDL_GetPerformanceFrequency();
    const double framePeriod = clockFreq / baseFps;
    double nextFrame = (double)SDL_GetPerformanceCounter();

    while (running)
    {
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            switch (event.type)
            {
            case SDL_QUIT:
                running = false;
                break;
            case SDL_WINDOWEVENT:
                if (event.window.event == SDL_WINDOWEVENT_CLOSE)
                {
                    running = false;
                }
                break;
            case SDL_MOUSEMOTION:
            case SDL_MOUSEBUTTONDOWN:
                if (gModernOn && gModern.wantCursor() && (event.type == SDL_MOUSEMOTION || event.button.button == SDL_BUTTON_LEFT))
                {
                    int ww = 1, wh = 1, rw = 1, rh = 1;
                    SDL_GetWindowSize(window, &ww, &wh);
                    SDL_GetRendererOutputSize(renderer, &rw, &rh);
                    const double mx = (event.type == SDL_MOUSEMOTION ? event.motion.x : event.button.x) * (double)rw / std::max(1, ww);
                    const double my = (event.type == SDL_MOUSEMOTION ? event.motion.y : event.button.y) * (double)rh / std::max(1, wh);
                    gModern.mouseEvent(mx, my, event.type == SDL_MOUSEBUTTONDOWN);
                }
                break;
            default:
                break;
            }
        }
        {
            const bool wantCur = (gModernOn && gModern.wantCursor()) || !gApplied.fullscreen;
            static int curState = -1;
            if (curState != (wantCur ? 1 : 0)) { curState = wantCur ? 1 : 0; SDL_ShowCursor(wantCur ? SDL_ENABLE : SDL_DISABLE); }
        }

        const Uint8* keys = SDL_GetKeyboardState(NULL);
#define KEY_EDGE(sc) (keys[sc] && !prevKeys[sc])
        const bool escEdge = KEY_EDGE(SDL_SCANCODE_ESCAPE);
        const bool menuKeyEdge = KEY_EDGE(SDL_SCANCODE_TAB) || KEY_EDGE(SDL_SCANCODE_F1);
        const bool altHeld = keys[SDL_SCANCODE_LALT] || keys[SDL_SCANCODE_RALT];
        const bool altEnter = altHeld && keys[SDL_SCANCODE_RETURN];
        Controller& controller1 = engine->getController1();

        if (KEY_EDGE(SDL_SCANCODE_F) || (altHeld && KEY_EDGE(SDL_SCANCODE_RETURN)))
        {
            gMenu.s.fullscreen = !gMenu.s.fullscreen;
            applySettings(gMenu.s);
            gModern.notifyFullscreen();
        }
        if (KEY_EDGE(SDL_SCANCODE_F2))
        {
            gMenu.s.modern = !gMenu.s.modern;
            applySettings(gMenu.s);
            if (gMenu.s.modern)
            {
                gModern.popups = true;
            }
        }
        if (KEY_EDGE(SDL_SCANCODE_F6) && gModernOn)
        {
            gModern.triggerBug();
        }
        if (KEY_EDGE(SDL_SCANCODE_F4))
        {
            gModern.guides = !gModern.guides;
        }
        if (KEY_EDGE(SDL_SCANCODE_F3))
        {
            gModern.disablePopups();
            suppress = true;
        }
        const bool modal = gModernOn && gModern.modalActive();
        if (modal != gModalPause)
        {
            gModalPause = modal;
            updateAudioPause();
        }

        if (gMenuOpen)
        {
            controller1.setButtonState(BUTTON_A, false);
            controller1.setButtonState(BUTTON_B, false);
            controller1.setButtonState(BUTTON_SELECT, false);
            controller1.setButtonState(BUTTON_START, false);
            controller1.setButtonState(BUTTON_UP, false);
            controller1.setButtonState(BUTTON_DOWN, false);
            controller1.setButtonState(BUTTON_LEFT, false);
            controller1.setButtonState(BUTTON_RIGHT, false);

            bool confirm = keys[SDL_SCANCODE_RETURN] || keys[SDL_SCANCODE_KP_ENTER] || keys[SDL_SCANCODE_X];
            bool back = escEdge || menuKeyEdge || KEY_EDGE(SDL_SCANCODE_Z);
            smbmenu::Result r = gMenu.update(keys[SDL_SCANCODE_UP] != 0, keys[SDL_SCANCODE_DOWN] != 0,
                keys[SDL_SCANCODE_LEFT] != 0, keys[SDL_SCANCODE_RIGHT] != 0, confirm, back);

            switch (r)
            {
            case smbmenu::RES_CHANGED:
                applySettings(gMenu.s);
                break;
            case smbmenu::RES_SAVE:
                if (saveConfigFile(gMenu.s))
                {
                    showMessage(SDL_MESSAGEBOX_INFORMATION, "Settings saved.");
                }
                else
                {
                    showMessage(SDL_MESSAGEBOX_ERROR, "Could not save the settings:\n" + gConfigPath);
                }
                nextFrame = (double)SDL_GetPerformanceCounter();
                break;
            case smbmenu::RES_EXPORT:
                exportStandalone();
                nextFrame = (double)SDL_GetPerformanceCounter();
                break;
            case smbmenu::RES_RESET:
                gPendingCoins = 0;
                engine->reset();
                gMenuOpen = false;
                break;
            case smbmenu::RES_QUIT:
                running = false;
                break;
            case smbmenu::RES_RESUME:
                gMenuOpen = false;
                break;
            default:
                break;
            }
            if (!gMenuOpen)
            {
                updateAudioPause();
            }

            if (gMenuOpen)
            {
                gMenu.draw(menuBuffer, frozenBuffer, RENDER_WIDTH, RENDER_HEIGHT);
                present(menuBuffer);
            }
            else
            {
                present(frozenBuffer);
            }
        }
        else if (modal)
        {
            controller1.setButtonState(BUTTON_A, false);
            controller1.setButtonState(BUTTON_B, false);
            controller1.setButtonState(BUTTON_SELECT, false);
            controller1.setButtonState(BUTTON_START, false);
            controller1.setButtonState(BUTTON_UP, false);
            controller1.setButtonState(BUTTON_DOWN, false);
            controller1.setButtonState(BUTTON_LEFT, false);
            controller1.setButtonState(BUTTON_RIGHT, false);

            gModern.advanceTime();
            const bool confirm = KEY_EDGE(SDL_SCANCODE_RETURN) || KEY_EDGE(SDL_SCANCODE_KP_ENTER) || KEY_EDGE(SDL_SCANCODE_X) || KEY_EDGE(SDL_SCANCODE_SPACE);
            gModern.modalFrame(KEY_EDGE(SDL_SCANCODE_LEFT), KEY_EDGE(SDL_SCANCODE_RIGHT), confirm);
            suppress = true;
            processModernCommands(engine);
            playSfx(gModern.takeSfx());
            present(displayBuffer, true, !gModern.launcherActive());
        }
        else
        {
            gModern.advanceTime();
            // ---- title screen detection (OperMode == 0, menu task) ----
            // The game's menu is only really there while its own "1 PLAYER GAME" /
            // "2 PLAYER GAME" text is on screen. When the demo starts that text scrolls
            // away to the left; the shift is found by matching the last rendered frame,
            // and our SETTINGS line is moved by the same amount.
            bool titleState = false;
            bool title = false;       // title menu showing and not scrolled: input allowed
            int players = 0;
            if (RENDER_WIDTH == 256 && (RENDER_HEIGHT == 240 || RENDER_HEIGHT == 224))
            {
                titleState = (engine->peekRam(0x0770) == 0) && (engine->peekRam(0x0772) == 3);
                players = engine->peekRam(0x077A) & 1;
                if (titleState)
                {
                    int shift = smbmenu::findTitleShift(renderBuffer, RENDER_WIDTH, RENDER_HEIGHT, yOff, gMenu.font, titleShiftHint);
                    titleShiftHint = shift >= 0 ? shift : 0;
                    title = (shift == 0);
                    engine->pokeRam(0x07a2, 0x18);   // the attract-mode demo never starts
                }
            }
            const bool selKey = keys[SDL_SCANCODE_BACKSPACE] != 0;
            const bool selEdge = KEY_EDGE(SDL_SCANCODE_BACKSPACE);
            bool passSelect = selKey;
            bool openFromTitle = false;

            if (!title)
            {
                onSettingsItem = false;
                selectBlocked = false;
            }
            else if (onSettingsItem)
            {
                if (selEdge)
                {
                    onSettingsItem = false;   // game toggles 2P -> 1P
                }
                else
                {
                    passSelect = false;
                    if (KEY_EDGE(SDL_SCANCODE_RETURN) || KEY_EDGE(SDL_SCANCODE_X))
                    {
                        openFromTitle = true;
                    }
                }
            }
            else if (selEdge && players == 1)
            {
                onSettingsItem = true;        // 2P -> SETTINGS: do not pass this press on
                selectBlocked = true;
            }
            if (selectBlocked)
            {
                if (!selKey) selectBlocked = false;
                else passSelect = false;
            }

            const bool gameInput = !onSettingsItem;
            controller1.setButtonState(BUTTON_A, gameInput && keys[SDL_SCANCODE_X]);
            controller1.setButtonState(BUTTON_B, gameInput && keys[SDL_SCANCODE_Z]);
            controller1.setButtonState(BUTTON_SELECT, passSelect);
            controller1.setButtonState(BUTTON_START, gameInput && keys[SDL_SCANCODE_RETURN] && !altEnter);
            controller1.setButtonState(BUTTON_UP, gameInput && keys[SDL_SCANCODE_UP]);
            controller1.setButtonState(BUTTON_DOWN, gameInput && keys[SDL_SCANCODE_DOWN]);
            const bool inverted = gModernOn && gModern.controlsInverted();
            controller1.setButtonState(BUTTON_LEFT, gameInput && keys[inverted ? SDL_SCANCODE_RIGHT : SDL_SCANCODE_LEFT]);
            controller1.setButtonState(BUTTON_RIGHT, gameInput && keys[inverted ? SDL_SCANCODE_LEFT : SDL_SCANCODE_RIGHT]);

            {
                const bool anyHeld = keys[SDL_SCANCODE_RETURN] || keys[SDL_SCANCODE_KP_ENTER] || keys[SDL_SCANCODE_X] || keys[SDL_SCANCODE_Z]
                    || keys[SDL_SCANCODE_UP] || keys[SDL_SCANCODE_DOWN] || keys[SDL_SCANCODE_LEFT] || keys[SDL_SCANCODE_RIGHT]
                    || keys[SDL_SCANCODE_SPACE] || keys[SDL_SCANCODE_BACKSPACE];
                if (suppress && !anyHeld)
                {
                    suppress = false;
                }
                if (suppress)
                {
                    controller1.setButtonState(BUTTON_A, false);
                    controller1.setButtonState(BUTTON_B, false);
                    controller1.setButtonState(BUTTON_SELECT, false);
                    controller1.setButtonState(BUTTON_START, false);
                    controller1.setButtonState(BUTTON_UP, false);
                    controller1.setButtonState(BUTTON_DOWN, false);
                    controller1.setButtonState(BUTTON_LEFT, false);
                    controller1.setButtonState(BUTTON_RIGHT, false);
                }
            }

            if (keys[SDL_SCANCODE_R])
            {
                engine->reset();
            }

            if (escEdge)
            {
                running = false;
                break;
            }

            // hit-stop after a big hit and the fake lag spikes: the game simply does not advance
            const bool frozenFrame = gModernOn && gModern.frameFrozen();
            if (!frozenFrame)
            {
                engine->update();
                if (gModernOn)
                {
                    for (int extra = 1; extra < gModern.speedMult(); extra++)
                    {
                        engine->update();   // the paid "skip the countdown": the game runs three times as fast for a moment
                    }
                }
                if (gModernOn)
                {
                    const bool live = !suppress;
                    modern::Input mi;
                    mi.right = live && gameInput && keys[SDL_SCANCODE_RIGHT];
                    mi.left = live && gameInput && keys[SDL_SCANCODE_LEFT];
                    mi.down = live && gameInput && keys[SDL_SCANCODE_DOWN];
                    mi.up = live && gameInput && keys[SDL_SCANCODE_UP];
                    mi.a = live && gameInput && keys[SDL_SCANCODE_X];
                    mi.b = live && gameInput && keys[SDL_SCANCODE_Z];
                    mi.start = live && gameInput && keys[SDL_SCANCODE_RETURN] && !altEnter;
                    for (int q = 0; q < 5; q++)
                    {
                        mi.snd[q] = engine->soundEvent(q);
                    }
                    gModern.tick([engine](int a) { return (int)engine->peekRam((uint16_t)a); }, mi);
                    {
                        const int key = (engine->peekRam(0x075f) << 16) | (engine->peekRam(0x075c) << 8) | engine->peekRam(0x0760);
                        if (engine->peekRam(0x0770) == 1 && key != goalKey)
                        {
                            goalKey = key;
                            engine->saveState(probeState);
                            probe->loadState(probeState);
                            int kind = 0;
                            const int col = probe->scanGoal(kind);
                            // the game's renderer runs one screen (16 columns) ahead of the object list count
                            gModern.setGoal(col >= 0 ? col + 16 : -1, kind);
                        }
                    }
                    {
                        std::string ct, cm;
                        if (gModern.takeNativeCrash(ct, cm))
                        {
                            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, ct.c_str(), cm.c_str(), window);
                            nextFrame = (double)SDL_GetPerformanceCounter();
                            gModern.startGlitch(37);
                        }
                    }
                    if (gModern.snapshotDue())
                    {
                        Snapshot snap;
                        snap.stamp = gModern.playFrameCount();
                        engine->saveState(snap.data);
                        gSnapshots.push_back(std::move(snap));
                        while (gSnapshots.size() > 24)
                        {
                            gSnapshots.pop_front();
                        }
                    }
                }
                if (gModernOn && gPendingCoins > 0)
                {
                    // one coin per frame: several at once overflow the game's video update buffer
                    engine->giveCoin();
                    gPendingCoins--;
                    gModern.resync([engine](int a) { return (int)engine->peekRam((uint16_t)a); });
                }
                engine->render(renderBuffer);

                // renderBuffer stays exactly as the game drew it (it is what the title screen
                // detection reads); the title menu changes are made on a copy for display.
                memcpy(displayBuffer, renderBuffer, sizeof renderBuffer);
                gModern.xtexts.clear();
                if (titleState)
                {
                    int shift = smbmenu::findTitleShift(renderBuffer, RENDER_WIDTH, RENDER_HEIGHT, yOff, gMenu.font, titleShiftHint);
                    if (shift >= 0)
                    {
                        smbmenu::liftTitleMenu(displayBuffer, RENDER_WIDTH, RENDER_HEIGHT, yOff, shift);
                        smbmenu::drawTitleOption(displayBuffer, RENDER_WIDTH, RENDER_HEIGHT, yOff,
                            onSettingsItem && shift == 0, players, gMenu.font, titleTextColor, shift);
                    }
                    wobbleTitleLogo(displayBuffer, RENDER_WIDTH, RENDER_HEIGHT, yOff);
                    if (gModernOn && shift >= 0)
                    {
                        // the title's own pixel font is replaced by the HUD font
                        const uint32_t sky = displayBuffer[(size_t)1 * RENDER_WIDTH + 1];
                        const int W = RENDER_WIDTH, H = RENDER_HEIGHT;
                        const int tx = smbmenu::TITLE_TEXT_X - shift;
                        static const char* const menu[3] = { "1 PLAYER GAME", "2 PLAYER GAME", "SETTINGS" };
                        const int rows[3] = { smbmenu::TITLE_ROW1 - smbmenu::TITLE_LIFT, smbmenu::TITLE_ROW2 - smbmenu::TITLE_LIFT, smbmenu::TITLE_ROW3 };
                        for (int i = 0; i < 3; i++)
                        {
                            const TextBand b = eraseWhiteText(displayBuffer, W, H, tx - 1, rows[i] - yOff - 1, tx + 13 * 8 + 3, rows[i] - yOff + 9, sky);
                            if (b.count > 12) gModern.xtexts.push_back({ (double)b.x0, (double)(rows[i] - yOff + 8), menu[i], 8.6, 0 });
                        }
                        const TextBand cp = eraseWhiteText(displayBuffer, W, H, 24 - shift, gTitleSignBottom + 7, 232 - shift, gTitleSignBottom + 16, sky);
                        if (cp.count > 30) gModern.xtexts.push_back({ (cp.x0 + cp.x1) / 2.0, (double)(cp.y1 + 1), "\xC2\xA9 1985 NINTENDO", 8.0, 1 });
                        const TextBand tp = eraseWhiteText(displayBuffer, W, H, 60 - shift, 180 - yOff, 232 - shift, 196 - yOff, sky);
                        if (tp.count > 30)
                        {
                            char tb[32]; int top = 0;
                            for (int i = 0; i < 6; i++) top = top * 10 + (engine->peekRam((uint16_t)(0x07d7 + i)) % 10);
                            snprintf(tb, sizeof tb, "TOP- %06d", top);
                            gModern.xtexts.push_back({ (tp.x0 + tp.x1) / 2.0, (double)(tp.y1 + 1), tb, 8.0, 1 });
                        }
                    }
                }
                else if (gModernOn && gModern.introScreen)
                {
                    const uint32_t bk = displayBuffer[(size_t)1 * RENDER_WIDTH + 1];
                    const int W = RENDER_WIDTH, H = RENDER_HEIGHT;
                    const TextBand wt = eraseWhiteText(displayBuffer, W, H, 0, 70 - yOff, W, 100 - yOff, bk, false);
                    if (wt.count > 20)
                    {
                        char tb[32]; snprintf(tb, sizeof tb, "WORLD %d-%d", engine->peekRam(0x075f) + 1, engine->peekRam(0x075c) + 1);
                        gModern.xtexts.push_back({ (wt.x0 + wt.x1) / 2.0, (double)(wt.y1 + 1), tb, 9.6, 1 });
                    }
                    const TextBand lt = eraseWhiteText(displayBuffer, W, H, 0, 104 - yOff, W, 136 - yOff, bk, false);
                    if (lt.count > 6)
                    {
                        char tb[32]; snprintf(tb, sizeof tb, "\xC3\x97  %d", engine->peekRam(0x075a) + 1);
                        gModern.xtexts.push_back({ (double)lt.x0, (double)(lt.y1 + 1), tb, 9.6, 0 });
                    }
                }

                if (gModernOn)
                {
                    gModern.postProcess(displayBuffer, RENDER_WIDTH, RENDER_HEIGHT, yOff);
                }
            }
            if (gModernOn)
            {
                processModernCommands(engine);
                playSfx(gModern.takeSfx());
            }

            if (menuKeyEdge || openFromTitle)
            {
                gModern.notifySettingsOpened();
                memcpy(frozenBuffer, displayBuffer, sizeof displayBuffer);
                gMenu.sync(keys[SDL_SCANCODE_UP] != 0, keys[SDL_SCANCODE_DOWN] != 0,
                    keys[SDL_SCANCODE_LEFT] != 0, keys[SDL_SCANCODE_RIGHT] != 0,
                    keys[SDL_SCANCODE_RETURN] || keys[SDL_SCANCODE_KP_ENTER] || keys[SDL_SCANCODE_X], true);
                gMenuOpen = true;
                updateAudioPause();
            }

            present(displayBuffer, true);
        }

        memcpy(prevKeys, keys, sizeof prevKeys);

        // Hold the frame rate at exactly the configured value. If we are more than one and a
        // half frames behind (window dragged, dialog shown, slow machine) just carry on from
        // now instead of rushing to catch up (which would run the game too fast).
        nextFrame += framePeriod;
        double now = (double)SDL_GetPerformanceCounter();
        if (now - nextFrame > framePeriod * 1.5)
        {
            nextFrame = now;
        }
        else
        {
            for (;;)
            {
                double remainingMs = (nextFrame - now) * 1000.0 / clockFreq;
                if (remainingMs <= 0.0)
                {
                    break;
                }
                if (remainingMs > 1.5)
                {
                    SDL_Delay((Uint32)(remainingMs - 1.0));
                }
                now = (double)SDL_GetPerformanceCounter();
            }
        }
    }
#undef KEY_EDGE

    closeAudioDevice();
    smbEngine = nullptr;
    delete engine;
}

int main(int argc, char** argv)
{
    if (!initialize(argc, argv))
    {
        shutdown();
        return 1;
    }

    mainLoop();
    shutdown();
    return 0;
}
