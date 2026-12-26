# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.2.5] - 2026-12-26

- Adapted to LeviLamina v26.60.14
- Added multiple methods for handling pitch range
- Unified all color editors
- Removed `IgnoreDistanceLimit`
- Improved polyphony handling
- Improved playback modes
- Improved CI

## [1.2.4] - 2026-12-03

- Adapted to LeviLamina v26.60.12
- LIP: Add `utility` to info.tags

## [1.2.3] - 2026-11-21

- Adapted to LeviLamina v26.60.8
- Add concurrent note block tuning support
- Add play&pause hotkey `P`
- Add through-wall rendering support
- Add transition animation for block rendering
- Add mod settings to customize UI and data options
- Add song playback speed adjustment
- Add octave folding (wrap out-of-range notes by ±12 semitones while preserving in-range notes)
- Refactor UI layout
- Refactor NBS parser
- Center the song title in Now Playing
- Keep displaying Now Playing while paused
- Update documentation

## [1.2.2] - 2026-11-15

- Fix memory leak
- Optimized auto rotate

## [1.2.1] - 2026-11-14

- Adapted to LeviLamina v26.20.7
- Optimized preview songs
- Optimized auto rotate
- Updated Chinese translation

## [1.2.0] - 2026-11-10

- Adapted LeviLamina v26.60.6
- Add Chinese translation
- Move the `songs` directory to the plugin's root directory (**existing songs must be migrated manually to the new path**)
- Fix the issue with player head rotation
- Fix the display position of the elapsed/remaining time in Now Playing
- Fix the display issue of missing instrument notifications
- Fix the issue where colors failed to reset when color gradient was enabled

## [1.1.0] - 2026-11-07

- Adapt LeviLamina v26.60.3

## [1.0.2] - 2026-11-01

- Adapted LeviLamina v26.51.9
​- Added Note Mapping
​- Added support for v6 nbs files
​- Added display of file parsing error reasons
​- Optimized playback latency
​- Adjusted default configuration
​- Fixed handling issues with certain notes
​- Fixed memory leak under specific conditions
​- Removed in-UI copy and paste configuration feature
​- Removed scrollbars from certain UI sections
- Removed Jelly shape mode

## [1.0.1] - 2026-10-25

- Adapted LeviLamina v26.51.8
- Add preview song feature
- Add nbs file corruption check
- Keep Now Playing visible in NoteBot main UI
- Fix NoteBot Songs UI style
- Fix play tick delay in server
- Remove main menu scrollbar
- Format NowPlaying playback time

## [1.0.0] - 2026-10-07

- Init