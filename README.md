# SuperModernBros

A parody "Modern Experience" version of Super Mario Bros. for Windows: fake launcher and sign-in, cookie banners,
achievements, loot boxes, paid revives, "AI upscaling", FrameGen ghosting, fake bugs and live-service pop-ups,
and plenty more. It is satire of modern game monetisation; everything is fake and nothing is ever charged.

## Screenshots

Rendered from the game's own post-processing and overlay code on a test scene (blocks and terrain only, no characters or ROM data).

| Day | Underwater | Castle |
|---|---|---|
| ![Day](docs/screenshots/day.png) | ![Underwater](docs/screenshots/underwater.png) | ![Castle](docs/screenshots/castle.png) |

| Night | Live-service HUD | Survey pop-up | Ad pop-up |
|---|---|---|---|
| ![Night](docs/screenshots/night.png) | ![HUD](docs/screenshots/live-service-ui.png) | ![Survey](docs/screenshots/survey-popup.png) | ![Ad](docs/screenshots/ad-popup.png) |

## ROM required (not included)

This repository contains **no Nintendo code or assets**. You need your own legally obtained
*Super Mario Bros. (JU) (PRG0)* `.nes` file. On first launch the game asks for it, validates it and remembers the location.
You can also drop the `.nes` on the exe or put it next to it. **Never commit or share the ROM.**

## Build

`./build_windows.sh` (MinGW-w64 + SDL2). The GitHub Actions workflow builds the exe on every push and attaches it as an artifact.

## Credits

Built on [MitchellSternke/SuperMarioBros-C](https://github.com/MitchellSternke/SuperMarioBros-C), a C++ translation
of the original game's 6502 code. That project states no license, so **no license is granted for this repository yet**;
check with the upstream author before redistributing publicly.
Not affiliated with or endorsed by Nintendo. Super Mario Bros. is a trademark of Nintendo.
