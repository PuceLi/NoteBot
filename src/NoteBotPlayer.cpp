#include "NoteBotPlayer.h"
#include "NBSDecoder.h"
#include "NoteBlockInteraction.h"
#include "ui/translation.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/thread/ThreadPoolExecutor.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/sound/SoundEngine.h"
#include "mc/deps/shared_types/v1_26_20/block/NoteBlockInstrumentEnum.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/GameType.h"
#include "mc/world/level/Level.h"
#include <algorithm>
#include <cmath>
#include <string_view>

namespace notebot {
namespace {
struct PendingSong {
    Song song;
    bool preview = false;
};

// A nonzero result resumes this chord on the next playback step.
template <class T, class Play>
size_t playChord(const std::vector<T>& notes, size_t next, const NoteBotConfig& config, Play play) {
    if (!config.polyphonic && next != 0) return 0;
    for (; next < notes.size(); ++next) {
        if (!play(notes[next])) continue;
        if (!config.polyphonic) return 0;
        if (config.playingMode == NoteBotConfig::PlayingMode::Sequential && next + 1 < notes.size())
            return next + 1;
    }
    return 0;
}

std::string pathToUtf8(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

std::string_view previewSoundName(Instrument instrument) {
    switch (instrument) {
    case Instrument::Harp: return "note.harp";
    case Instrument::Bass: return "note.bass";
    case Instrument::BassDrum: return "note.bd";
    case Instrument::Snare: return "note.snare";
    case Instrument::Hat: return "note.hat";
    case Instrument::Guitar: return "note.guitar";
    case Instrument::Flute: return "note.flute";
    case Instrument::Bell: return "note.bell";
    case Instrument::Chime: return "note.chime";
    case Instrument::Xylophone: return "note.xylobone";
    case Instrument::IronXylophone: return "note.iron_xylophone";
    case Instrument::CowBell: return "note.cow_bell";
    case Instrument::Didgeridoo: return "note.didgeridoo";
    case Instrument::Bit: return "note.bit";
    case Instrument::Banjo: return "note.banjo";
    case Instrument::Pling: return "note.pling";
    case Instrument::Trumpet: return "note.trumpet";
    case Instrument::TrumpetExposed: return "note.trumpet_exposed";
    case Instrument::TrumpetWeathered: return "note.trumpet_weathered";
    case Instrument::TrumpetOxidized: return "note.trumpet_oxidized";
    case Instrument::Zombie:
    case Instrument::Skeleton:
    case Instrument::Creeper:
    case Instrument::Dragon:
    case Instrument::WitherSkeleton:
    case Instrument::Piglin:
    case Instrument::None:
    case Instrument::Size: return {};
    }
    return {};
}

std::string instrumentName(int instrument) {
    if (instrument < 0 || instrument >= static_cast<int>(Instrument::Size))
        return ui::format("notebot.missing.unknown_instrument", instrument);
    auto name = ui::translate("notebot.instrument." + std::to_string(instrument));
    std::replace(name.begin(), name.end(), '_', ' ');
    return name;
}

std::string describeMissingNote(const NoteBlockManager::RequiredNote& missing) {
    const bool outOfRange = missing.pitch < 0 || missing.pitch > 24;
    std::string description = outOfRange
        ? ui::format("notebot.status.missing.pitch_out_of_range", missing.pitch)
        : ui::format("notebot.status.missing.pitch", missing.pitch);
    if (missing.customInstrument) {
        return ui::format("notebot.status.missing.custom",
            description, missing.instrument);
    } else if (missing.instrument >= static_cast<int>(Instrument::Zombie)) {
        return ui::format("notebot.status.missing.non_melodic",
            description, instrumentName(missing.instrument), missing.instrument);
    } else if (missing.instrument >= 0) {
        return ui::format("notebot.status.missing.instrument",
            description, instrumentName(missing.instrument), missing.sourceInstrumentId, missing.instrument);
    }
    return description;
}
}

NoteBotPlayer::NoteBotPlayer() : mDecodeState(std::make_shared<DecodeState>()), mConfig(notebot::getConfig()) {
    publishDisplayState();
}
NoteBotPlayer::~NoteBotPlayer() { updatePreviewSounds(true); }

bool NoteBotPlayer::loadSong(const std::filesystem::path& filePath) {
    return queueSong(filePath, false);
}

bool NoteBotPlayer::previewSong(const std::filesystem::path& filePath) {
    return queueSong(filePath, true);
}

bool NoteBotPlayer::queueSong(const std::filesystem::path& filePath, bool preview) {
    const auto state = mDecodeState;
    uint64_t generation = 0;
    {
        std::lock_guard lock(state->mutex);
        state->outcome.reset();
        generation = ++state->latest;
    }
    // 解码放到后台线程，避免在渲染线程上读文件；locale 在此线程确定后传给工作线程
    const std::string locale(ui::minecraftLocaleCode());
    ll::thread::ThreadPoolExecutor::getDefault().execute([state, generation, filePath, preview, locale] {
        ui::ScopedLocaleOverride guard(locale);
        auto result = NBSDecoder::decodeWithError(filePath, preview);
        DecodeOutcome outcome;
        outcome.generation = generation;
        outcome.preview = preview;
        outcome.path = filePath;
        outcome.song = std::move(result.song);
        outcome.error = std::move(result.error);
        std::lock_guard lock(state->mutex);
        if (state->latest == generation) state->outcome = std::move(outcome);
    });
    return true;
}

void NoteBotPlayer::refreshSongWarning() {
    mSongWarning.clear();
    if (!mSong) return;
    size_t unsupportedPitchCount = 0;
    size_t unsupportedInstrumentCount = 0;
    int firstPitchTick = -1;
    int firstPitch = 0;
    int firstCustomInstrumentTick = -1;
    int firstCustomInstrument = -1;
    const PlaybackPitches pitches(*mSong, mPreviewMode ? PitchConversion{PitchMode::Off} : mConfig.pitchConversion);
    for (const auto& [tick, note] : mSong->notesMap) {
        const int pitch = pitches.pitchFor(note);
        if (!mPreviewMode && (pitch < 0 || pitch > 24)) {
            if (unsupportedPitchCount == 0) {
                firstPitchTick = tick;
                firstPitch = pitch;
            }
            ++unsupportedPitchCount;
        }
        if (note.customInstrument) {
            if (unsupportedInstrumentCount == 0) {
                firstCustomInstrumentTick = tick;
                firstCustomInstrument = note.sourceInstrumentId;
            }
            ++unsupportedInstrumentCount;
        }
    }
    if (unsupportedPitchCount > 0) {
        mSongWarning = ui::format("notebot.warning.out_of_range",
            unsupportedPitchCount, firstPitchTick, firstPitch);
    }
    if (unsupportedInstrumentCount > 0) {
        if (!mSongWarning.empty()) mSongWarning += "; ";
        mSongWarning += ui::format("notebot.warning.custom_instruments",
            unsupportedInstrumentCount, firstCustomInstrument, firstCustomInstrumentTick);
    }
}

void NoteBotPlayer::play() {
    mPendingControl.store(ControlRequest::Play, std::memory_order_release);
}

void NoteBotPlayer::pause() {
    mPendingControl.store(ControlRequest::Pause, std::memory_order_release);
}

void NoteBotPlayer::togglePlayback() {
    const auto state = getDisplayState();
    if (!state.hasSong) return;
    if (state.isPlaying) pause(); else play();
}

void NoteBotPlayer::stop() {
    mPendingControl.store(ControlRequest::Stop, std::memory_order_release);
}

void NoteBotPlayer::stopInternal() {
    updatePreviewSounds(true);
    mIsPlaying   = false;
    mPreviewMode = false;
    mCurrentTick = 0;
    mNextChordNote = 0;
    mPlaybackClock.reset();
    mNextPitchRefreshTime = {};
    mStage = Stage::Ready;
    mTuneTargets.clear();
    mError.clear();
    mWorldPaused.store(false, std::memory_order_release);
    mHasSimulationTick = false;
    mHasWorldPlaybackTick = false;
    refreshSongWarning();
}

void NoteBotPlayer::updatePreviewSounds(bool stopAll) {
    if (mPreviewSoundHandles.empty()) return;
    auto clientRef = ll::service::getClientInstance();
    auto* client = clientRef ? &*clientRef : nullptr;
    if (!client) {
        mPreviewSoundHandles.clear();
        return;
    }

    auto& soundEngine = *client->getSoundEngine();
    if (stopAll) {
        for (const uint64 handle : mPreviewSoundHandles) soundEngine.stop(handle);
        mPreviewSoundHandles.clear();
        return;
    }

    std::erase_if(mPreviewSoundHandles, [&soundEngine](uint64 handle) {
        return !soundEngine.isPlayingSound(handle);
    });
}

void NoteBotPlayer::beginTuning() {
    if (!mSong) return;
    if (mStage == Stage::Tuning || mStage == Stage::Verifying) return;
    if (mSong->notesMap.empty()) {
        mStage = Stage::Error;
        mError = ui::translate("notebot.error.no_playable_notes");
        return;
    }
    if (mPreviewMode) {
        mStage = Stage::Playing;
        mIsPlaying = true;
        return;
    }
    auto clientRef = ll::service::getClientInstance();
    auto* player = clientRef ? clientRef->getLocalPlayer() : nullptr;
    if (!player) {
        mStage = Stage::Error;
        mError = ui::translate("notebot.error.no_world_playing");
        return;
    }
    scanAndMapNoteBlocks(player->getDimensionBlockSource(), BlockPos(player->getPosition()),
                         player->getEyePos(), mConfig.general.scanRadius);
    prepareTuneTargets();
    if (mTuneTargets.empty()) {
        mStage = Stage::Playing;
        mIsPlaying = true;
    }
}

void NoteBotPlayer::reset() {
    mSong.reset();
    mPreviewPitches.reset();
    mIsPlaying   = false;
    mPreviewMode = false;
    mCurrentTick = 0;
    mNextChordNote = 0;
    mPlaybackClock.reset();
    mNextPitchRefreshTime = {};
    mNextReadyScanTime = {};
    mAutoRefreshNearby = false;
    mNoteBlockManager.clear();
    mTuneTargets.clear();
    mStage = Stage::Ready;
    mError.clear();
    mSongWarning.clear();
    mWorldPaused.store(false, std::memory_order_release);
    mHasSimulationTick = false;
    mHasWorldPlaybackTick = false;
}

void NoteBotPlayer::prepareTuneTargets() {
    mTuneTargets.clear();
    const auto targets = mNoteBlockManager.getMappedBlocks();
    mTuneTargets.reserve(targets.size());
    mTickMappings.reserve(targets.size());
    mPlayedBlocks.reserve(targets.size());
    for (const auto& mapping : targets) {
        mTuneTargets.push_back({mapping.blockPos, mapping.requiredPitch, 0});
    }
    mTuneIndex = 0;
    mTunePasses = 0;
    mTunePlanReady = false;
    mIsPlaying = false;
    mError.clear();
    mStage = Stage::Tuning;
}

bool NoteBotPlayer::refreshTuneTarget(TuneTarget& target, BlockSource& blockSource) {
    if (!NoteBlockInteraction::isNoteBlock(blockSource, target.pos)) {
        mError = ui::translate("notebot.error.mapped_block_unavailable");
        return false;
    }
    const int current = NoteBlockInteraction::getNoteBlockPitch(blockSource, target.pos);
    if (current < 0 || current >= 25) {
        mError = ui::translate("notebot.error.mapped_block_unavailable");
        return false;
    }
    mNoteBlockManager.updateNoteBlockPitch(target.pos, current);
    target.remainingHits = (target.targetPitch - current + 25) % 25;
    return true;
}

bool NoteBotPlayer::updateTuneTargets() {
    auto clientRef = ll::service::getClientInstance();
    if (!clientRef) {
        mError = ui::translate("notebot.error.no_world_tuning");
        return false;
    }
    auto* player = clientRef->getLocalPlayer();
    if (!player) {
        mError = ui::translate("notebot.error.no_player_tuning");
        return false;
    }
    auto& blockSource = player->getDimensionBlockSource();

    for (auto& target : mTuneTargets) {
        if (!refreshTuneTarget(target, blockSource)) return false;
    }
    return true;
}

void NoteBotPlayer::tickTuning() {
    auto clientRef = ll::service::getClientInstance();
    auto* player = clientRef ? clientRef->getLocalPlayer() : nullptr;
    if (!player) {
        mStage = Stage::Error;
        mError = ui::translate("notebot.error.no_player_tuning");
        return;
    }
    auto& blockSource = player->getDimensionBlockSource();

    // Each block has its own acknowledgement, cooldown and retry state.
    for (auto& target : mTuneTargets) {
        if (!target.awaitingUpdate) continue;
        int pitch = NoteBlockInteraction::getNoteBlockPitch(blockSource, target.pos);
        if (pitch == target.pitchBefore) {
            if (const auto eventPitch = NoteBlockInteraction::noteEventPitch(
                    target.pos, target.eventSerialBefore)) {
                pitch = *eventPitch;
            }
        }
        if (pitch < 0) {
            mStage = Stage::Error;
            mError = ui::translate("notebot.error.block_disappeared");
            return;
        }
        if (pitch == target.pitchBefore) {
            if (++target.verifyTicks >= 40) {
                if (target.retryCount++ < 2) {
                    target.awaitingUpdate = false;
                    target.delay = 1;
                    continue;
                }
                mStage = Stage::Error;
                const auto& pos = target.pos;
                const auto delta = pos.center() - player->getPosition();
                const auto distance = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
                mError = ui::format("notebot.error.tuning_ignored",
                    pos.x, pos.y, pos.z, distance,
                    NoteBlockInteraction::noteEventPitch(pos, target.eventSerialBefore)
                        ? ui::translate("notebot.status.event_unchanged")
                        : ui::translate("notebot.status.event_none"));
                return;
            }
            continue;
        }
        target.remainingHits = (target.targetPitch - pitch + 25) % 25;
        target.retryCount = 0;
        mNoteBlockManager.updateNoteBlockPitch(target.pos, pitch);
        mNoteBlockManager.markNoteBlockHit(target.pos);
        target.awaitingUpdate = false;
        target.delay = mConfig.tuneIntervalTicks;
    }

    if (mStage == Stage::Verifying) {
        if (--mVerifyDelay > 0) return;
        if (!updateTuneTargets()) {
            mStage = Stage::Error;
            return;
        }
        mTuneIndex = 0;
        const bool done = std::all_of(mTuneTargets.begin(), mTuneTargets.end(),
                                     [](const TuneTarget& target) { return target.remainingHits == 0; });
        if (done) {
            if (player->getPlayerGameType() == GameType::Survival) {
                mStage = Stage::Playing;
                mIsPlaying = true;
            } else {
                mStage = Stage::Ready;
                mError = ui::translate("notebot.status.tuned_switch_to_survival");
            }
            return;
        }
        if (++mTunePasses >= 3) {
            mStage = Stage::Error;
            mError = ui::translate("notebot.error.tuning_no_update");
            return;
        }
        mStage = Stage::Tuning;
    }

    if (!mTunePlanReady) {
        if (!updateTuneTargets()) {
            mStage = Stage::Error;
            return;
        }
        mTunePlanReady = true;
    }
    const int limit = std::clamp(mConfig.concurrentTuneBlocks, 1, 20);
    int pending = static_cast<int>(std::count_if(mTuneTargets.begin(), mTuneTargets.end(),
        [](const TuneTarget& target) { return target.awaitingUpdate; }));
    bool rotationSet = false;
    for (auto& target : mTuneTargets) {
        if (target.awaitingUpdate || target.remainingHits == 0) continue;
        if (target.delay > 0) {
            --target.delay;
            continue;
        }
        if (pending >= limit) continue;
        if (!refreshTuneTarget(target, blockSource)) {
            mStage = Stage::Error;
            return;
        }
        if (target.remainingHits == 0) continue;
        target.pitchBefore = mNoteBlockManager.getCachedPitch(target.pos);
        target.eventSerialBefore = NoteBlockInteraction::noteEventSerial();
        if (mConfig.autoRotate && !rotationSet) {
            const auto rotation = NoteBlockInteraction::calculateRotation(player->getPosition(), target.pos);
            NoteBlockInteraction::setRenderRotation(player, rotation);
            rotationSet = true;
        }
        if (!NoteBlockInteraction::tuneNoteBlock(player, target.pos, false)) {
            mStage = Stage::Error;
            mError = ui::translate("notebot.error.tuning_interaction");
            return;
        }
        target.awaitingUpdate = true;
        target.verifyTicks = 0;
        ++pending;
    }
    mTuneIndex = 0;
    while (mTuneIndex < mTuneTargets.size() && mTuneTargets[mTuneIndex].remainingHits == 0 &&
           !mTuneTargets[mTuneIndex].awaitingUpdate) {
        ++mTuneIndex;
    }
    if (mTuneIndex == mTuneTargets.size()) {
        mStage = Stage::Verifying;
        mVerifyDelay = std::max(1, mConfig.checkNoteblocksDelay);
        return;
    }

}

void NoteBotPlayer::tick() {
    tickInternal();
    refreshPlaybackOverlay();
    publishDisplayState();
}

void NoteBotPlayer::refreshPlaybackOverlay() {
    if (mStage != Stage::Playing || !mIsPlaying || mPreviewMode ||
        mWorldPaused.load(std::memory_order_acquire) || (!mConfig.renderBoxes && !mConfig.renderText)) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < mNextPitchRefreshTime) return;
    auto client = ll::service::getClientInstance();
    auto* player = client ? client->getLocalPlayer() : nullptr;
    if (!player) return;
    mNoteBlockManager.refreshPitches(player->getDimensionBlockSource());
    mNextPitchRefreshTime = now + std::chrono::milliseconds(100);
}

void NoteBotPlayer::tickInternal() {
    updatePreviewSounds(false);
    std::optional<PendingSong> nextSong;
    std::optional<std::string> loadError;
    {
        std::optional<DecodeOutcome> outcome;
        {
            std::lock_guard lock(mDecodeState->mutex);
            if (mDecodeState->outcome) outcome = std::move(mDecodeState->outcome);
            mDecodeState->outcome.reset();
        }
        if (outcome) {
            if (!outcome->song) {
                loadError = ui::format("notebot.error.load_song",
                    pathToUtf8(outcome->path.filename()), outcome->error);
            } else if (outcome->song->notesMap.empty()) {
                loadError = ui::format("notebot.error.no_note_events",
                    pathToUtf8(outcome->path.filename()));
            } else {
                nextSong = PendingSong{std::move(*outcome->song), outcome->preview};
            }
        }
    }
    if (loadError) {
        mError = std::move(*loadError);
        if (!mSong) mStage = Stage::Error;
    }
    if (nextSong) {
        reset();
        mSong = std::move(nextSong->song);
        mPreviewMode = nextSong->preview;
        if (mPreviewMode) mPreviewPitches.emplace(*mSong, mConfig.pitchConversion);
        mAppliedPitchConversion = mConfig.pitchConversion;
        refreshSongWarning();
        mNextReadyScanTime = {};
        mAutoRefreshNearby = !mPreviewMode;
        if (mPreviewMode) {
            if (mSong->notesMap.empty()) {
                mStage = Stage::Error;
                mError = ui::translate("notebot.error.no_playable_notes");
            } else {
                mStage = Stage::Playing;
                mIsPlaying = true;
            }
        }
    }

    if (mSong && mAppliedPitchConversion != mConfig.pitchConversion) {
        mAppliedPitchConversion = mConfig.pitchConversion;
        if (mPreviewMode) {
            mPreviewPitches.emplace(*mSong, mConfig.pitchConversion);
        } else {
            // A different pitch set needs a new mapping and tuning pass.
            const bool restart = mIsPlaying || mStage == Stage::Tuning || mStage == Stage::Verifying;
            stopInternal();
            mAutoRefreshNearby = true;
            mNextReadyScanTime = {};
            mNoteBlockManager.mapSongToNoteBlocks(*mSong,
                mConfig.mode == NoteBotConfig::NotebotMode::Auto, mConfig.noteMap,
                mConfig.pitchConversion);
            if (restart) beginTuning();
        }
        refreshSongWarning();
    }

    const bool worldExited = mWorldExitRequested.exchange(false, std::memory_order_acq_rel);
    const bool clearRequested = mClearNoteBlocksRequested.exchange(false, std::memory_order_acq_rel);
    if (worldExited || clearRequested) {
        // Keep its playback state so it can continue from the menu
        const bool keepPreview = !clearRequested && mPreviewMode && mSong && mStage == Stage::Playing;
        if (!keepPreview) stopInternal();
        mNoteBlockManager.clear();
        mAutoRefreshNearby = false;
        if (keepPreview) {
            mPlaybackClock.reset();
            mHasSimulationTick = false;
            mHasWorldPlaybackTick = false;
            mWorldPaused.store(false, std::memory_order_release);
        }
    }

    const int scanRadius = mPendingScanRadius.exchange(-1, std::memory_order_acq_rel);
    if (scanRadius >= 0) {
        auto clientRef = ll::service::getClientInstance();
        if (clientRef) {
            auto& client = *clientRef;
            if (auto* player = client.getLocalPlayer()) {
                auto& blockSource = player->getDimensionBlockSource();
                scanAndMapNoteBlocks(blockSource, BlockPos(player->getPosition()),
                                     player->getEyePos(), scanRadius);
            }
        }
    }

    switch (mPendingControl.exchange(ControlRequest::None, std::memory_order_acq_rel)) {
    case ControlRequest::Play:
        if (mStage == Stage::Playing && mSong) {
            if (!mIsPlaying) {
                mPlaybackClock.reset();
                mHasWorldPlaybackTick = false;
            }
            mIsPlaying = true;
        } else {
            beginTuning();
        }
        break;
    case ControlRequest::Pause:
        if (mStage == Stage::Playing) {
            mIsPlaying = !mIsPlaying;
            mPlaybackClock.reset();
            mHasWorldPlaybackTick = false;
        }
        break;
    case ControlRequest::Stop: stopInternal(); break;
    case ControlRequest::None: break;
    }

    if (mStage == Stage::Playing && mIsPlaying && !mPreviewMode) {
        auto clientRef = ll::service::getClientInstance();
        auto* player = clientRef ? clientRef->getLocalPlayer() : nullptr;
        if (player && player->getPlayerGameType() != GameType::Survival) {
            mIsPlaying = false;
            mStage = Stage::Error;
            mError = ui::translate("notebot.error.survival_required");
            mWorldPaused.store(false, std::memory_order_release);
            return;
        }
    }

    const auto now = std::chrono::steady_clock::now();
    if (mAutoRefreshNearby && mSong && mStage == Stage::Ready && now >= mNextReadyScanTime) {
        mNextReadyScanTime = now + std::chrono::milliseconds(500);
        auto clientRef = ll::service::getClientInstance();
        auto* player = clientRef ? clientRef->getLocalPlayer() : nullptr;
        if (player) {
            auto& blockSource = player->getDimensionBlockSource();
            mNoteBlockManager.scanNearbyNoteBlocks(blockSource, BlockPos(player->getPosition()),
                                                    player->getEyePos(), mConfig.general.scanRadius);
            mNoteBlockManager.mapSongToNoteBlocks(*mSong,
                mConfig.mode == NoteBotConfig::NotebotMode::Auto, mConfig.noteMap,
                mConfig.pitchConversion);
        }
    }

    const bool activeBlockPlayback = mStage == Stage::Playing && mIsPlaying && !mPreviewMode;
    if (!mPreviewMode && mStage != Stage::Error && !activeBlockPlayback) {
        if (auto clientRef = ll::service::getClientInstance(); clientRef) {
            if (auto* player = clientRef->getLocalPlayer();
                player && !player->getLevel().getSimPaused()) {
                mNoteBlockManager.refreshPitches(player->getDimensionBlockSource());
            }
        }
    }

    bool worldTickAvailable = false;
    if (mStage == Stage::Tuning || mStage == Stage::Verifying || mStage == Stage::Playing) {
        auto clientRef = ll::service::getClientInstance();
        auto* client = clientRef ? &*clientRef : nullptr;
        auto* player = client ? client->getLocalPlayer() : nullptr;
        if (!client || (!mPreviewMode && !player)) {
            mWorldPaused.store(true, std::memory_order_release);
            mPlaybackClock.reset();
            mHasWorldPlaybackTick = false;
            return;
        }

        if (mPreviewMode) {
            mWorldPaused.store(false, std::memory_order_release);
            mHasSimulationTick = false;
        } else {
            // The pause menu can be open while a multiplayer world keeps ticking.
            bool paused = player->getLevel().getSimPaused();
            bool sameSimulationTick = false;
            if (auto levelRef = ll::service::getLevel(); levelRef) {
                worldTickAvailable = true;
                paused = paused || levelRef->getSimPaused();
                const uint64_t worldTick = levelRef->getCurrentTick().tickID;
                sameSimulationTick = mHasSimulationTick && worldTick == mLastSimulationTick;
                if (!sameSimulationTick) {
                    mLastSimulationTick = worldTick;
                    mHasSimulationTick = true;
                    mLastSimulationAdvance = std::chrono::steady_clock::now();
                }
            }
            const bool stalled = sameSimulationTick &&
                std::chrono::steady_clock::now() - mLastSimulationAdvance > std::chrono::milliseconds(500);
            mWorldPaused.store(paused || stalled, std::memory_order_release);
            if (paused || stalled) {
                mPlaybackClock.reset();
                mHasWorldPlaybackTick = false;
                return;
            }
            if (sameSimulationTick) return;
        }
    } else {
        mWorldPaused.store(false, std::memory_order_release);
    }

    if (mStage == Stage::Tuning || mStage == Stage::Verifying) {
        tickTuning();
        mNoteBlockManager.tick();
        return;
    }

    if (mStage != Stage::Playing || !mIsPlaying || !mSong) {
        mPlaybackClock.reset();
        mHasWorldPlaybackTick = false;
        return;
    }
    int ticksToPlay = 0;
    if (mPreviewMode || !worldTickAvailable) {
        if (!worldTickAvailable) mHasWorldPlaybackTick = false;
        ticksToPlay = mPlaybackClock.advance(std::chrono::steady_clock::now(), mConfig.playbackSpeed);
    } else {
        // In-world playback already has a canonical 20 Hz clock. Using the real-time clock here as well would add another 50 ms gate on top of each world tick.
        if (!mHasWorldPlaybackTick) {
            mPlaybackClock.reset();
            mHasWorldPlaybackTick = true;
        }
        ticksToPlay = mPlaybackClock.advanceWorld(mLastSimulationTick, mConfig.playbackSpeed);
    }
    if (ticksToPlay == 0) return;

    mPlayedBlocks.clear();
    for (int step = 0; step < ticksToPlay; ++step) {
        if (mCurrentTick > mSong->lastTick) {
            if (mConfig.autoPlay && !mPreviewMode) {
                mCurrentTick = 0;
            } else {
                stopInternal();
            }
            break;
        }

        if (mPreviewMode) {
            playPreviewNotesAtTick(mCurrentTick);
        } else {
            playNotesAtTick(mCurrentTick);
        }
        // Do not collapse the remaining chord into this frame during clock catch-up.
        if (mNextChordNote != 0) break;
        ++mCurrentTick;
        if (!mIsPlaying || mStage != Stage::Playing) break;
    }

    if (!mPreviewMode) mNoteBlockManager.tick(mPlayedBlocks);
}

void NoteBotPlayer::playPreviewNotesAtTick(int tick) {
    if (!mSong || !mPreviewPitches) return;

    auto clientRef = ll::service::getClientInstance();
    auto* client = clientRef ? &*clientRef : nullptr;
    if (!client) return;

    auto& soundEngine = *client->getSoundEngine();
    const float volume = 2.0f;
    if (mNextChordNote == 0) {
        mPreviewChord.clear();
        const auto range = mSong->notesMap.equal_range(tick);
        for (auto it = range.first; it != range.second; ++it) {
            if (!it->second.customInstrument) mPreviewChord.push_back(it->second);
        }
    }
    mNextChordNote = playChord(mPreviewChord, mNextChordNote, mConfig, [&](const Note& note) {
        Instrument instrument = note.instrument;
        if (mConfig.mode == NoteBotConfig::NotebotMode::Manual) {
            instrument = mapInstrument(note.sourceInstrumentId, note.instrument, mConfig.noteMap);
        }
        const auto sound = previewSoundName(instrument);
        if (sound.empty()) return false;
        const int convertedPitch = mPreviewPitches->pitchFor(note);
        const float pitch = std::pow(2.0f, (static_cast<float>(convertedPitch) - 12.0f) / 12.0f);
        const std::string soundName(sound);
        mPreviewSoundHandles.push_back(soundEngine.playUI(soundName, volume, pitch));
        return true;
    });
}

void NoteBotPlayer::playNotesAtTick(int tick) {
    if (!mSong) return;

    if (mNextChordNote == 0) mNoteBlockManager.getMappingsAtTick(tick, mTickMappings);
    if (mTickMappings.empty()) return;

    auto clientRef = ll::service::getClientInstance();
    if (!clientRef) return;

    auto& client = *clientRef;
    auto* player = client.getLocalPlayer();
    if (!player) return;

    if (player->getPlayerGameType() != GameType::Survival) {
        mIsPlaying = false;
        mStage = Stage::Error;
        mError = ui::translate("notebot.error.survival_required");
        return;
    }

    bool renderRotationSet = false;
    mNextChordNote = playChord(mTickMappings, mNextChordNote, mConfig, [&](const auto& mapping) {
        if (!NoteBlockInteraction::playNoteBlock(player, mapping.blockPos, mapping.requiredPitch,
                                                 mConfig.swingArm, mConfig.autoRotate && !renderRotationSet))
            return false;
        renderRotationSet = true;
        mPlayedBlocks.push_back(mapping.blockIndex);
        return true;
    });
}

void NoteBotPlayer::scanAndMapNoteBlocks(BlockSource& blockSource, const BlockPos& playerPos,
                                        const Vec3& eyePos, int radius) {
    mIsPlaying = false;
    mPreviewMode = false;
    refreshSongWarning();
    mCurrentTick = 0;
    mNextChordNote = 0;
    mPlaybackClock.reset();
    mNextReadyScanTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    mAutoRefreshNearby = true;
    mStage = Stage::Ready;
    mError.clear();
    mTuneTargets.clear();
    mNoteBlockManager.scanNearbyNoteBlocks(blockSource, playerPos, eyePos, radius);
    if (mSong) {
        mNoteBlockManager.mapSongToNoteBlocks(*mSong,
            mConfig.mode == NoteBotConfig::NotebotMode::Auto, mConfig.noteMap,
            mConfig.pitchConversion);
    }
}

NoteBotPlayer::DisplayState NoteBotPlayer::getDisplayState() const {
    std::lock_guard lock(mDisplayMutex);
    return mPublishedDisplay;
}

bool NoteBotPlayer::isPlaying() const {
    std::lock_guard lock(mDisplayMutex);
    return mPublishedDisplay.isPlaying;
}

bool NoteBotPlayer::hasSong() const {
    std::lock_guard lock(mDisplayMutex);
    return mPublishedDisplay.hasSong;
}

std::string NoteBotPlayer::getStatus() const {
    return getDisplayState().status;
}

void NoteBotPlayer::publishDisplayState() {
    std::lock_guard lock(mDisplayMutex);
    mPublishedDisplay.hasSong = mSong.has_value();
    mPublishedDisplay.isPlaying = mIsPlaying;
    mPublishedDisplay.isPaused = mStage == Stage::Playing && !mIsPlaying;
    mPublishedDisplay.isPreview = mPreviewMode;
    mPublishedDisplay.currentTick = mCurrentTick;
    if (mSong) {
        mPublishedDisplay.totalTicks = mSong->lastTick;
        if (mPublishedDisplay.songTitle != mSong->title) mPublishedDisplay.songTitle = mSong->title;
        if (mPublishedDisplay.songAuthor != mSong->author) mPublishedDisplay.songAuthor = mSong->author;
    } else {
        mPublishedDisplay.totalTicks = 0;
        mPublishedDisplay.songTitle.clear();
        mPublishedDisplay.songAuthor.clear();
    }
    if (mStage == Stage::Error || !mError.empty()) {
        if (mPublishedDisplay.status != mError) mPublishedDisplay.status = mError;
    } else {
        auto status = composeStatus();
        if (mPublishedDisplay.status != status) mPublishedDisplay.status = std::move(status);
    }
}

std::string NoteBotPlayer::composeStatus() const {
    if (mStage == Stage::Error || !mError.empty()) return mError;
    if (!mSong) return ui::translate("notebot.status.no_song_loaded");
    if (mWorldPaused.load(std::memory_order_acquire))
        return ui::translate("notebot.status.world_paused");
    if (mStage == Stage::Tuning && mTuneIndex < mTuneTargets.size()) {
        const auto& target = mTuneTargets[mTuneIndex];
        const int current = mNoteBlockManager.getCachedPitch(target.pos);
        return ui::format("notebot.status.tuning",
            mTuneIndex + 1, mTuneTargets.size(), current, target.targetPitch, target.remainingHits);
    }
    if (mStage == Stage::Tuning || mStage == Stage::Verifying)
        return ui::translate("notebot.status.checking_tuning");
    if (mIsPlaying) {
        if (mPreviewMode) {
            return mSongWarning.empty()
                ? ui::translate("notebot.status.previewing")
                : ui::format("notebot.status.previewing_warning", mSongWarning);
        }
        const auto diagnostics = mNoteBlockManager.getMappingDiagnostics();
        if (diagnostics.mapped == 0 && diagnostics.required > 0) {
            const auto& missing = diagnostics.missing.front();
            const auto missingDescription = describeMissingNote(missing);
            if (!mSongWarning.empty()) {
                return ui::format("notebot.status.no_matching_blocks_warning",
                    diagnostics.required, missingDescription, mSongWarning);
            }
            return ui::format("notebot.status.no_matching_blocks",
                diagnostics.required, missingDescription);
        }
        if (diagnostics.mapped == 0 && !mSongWarning.empty()) return mSongWarning;
        if (!diagnostics.missing.empty()) {
            const auto& missing = diagnostics.missing.front();
            const auto missingDescription = describeMissingNote(missing);
            if (!mSongWarning.empty()) {
                return ui::format("notebot.status.playing_missing_warning",
                    diagnostics.missing.size(), missingDescription, mSongWarning);
            }
            return ui::format("notebot.status.playing_missing",
                diagnostics.missing.size(), missingDescription);
        }
        if (!mSongWarning.empty())
            return ui::format("notebot.status.playing_warning", mSongWarning);
        return ui::translate("notebot.status.playing");
    }
    if (mCurrentTick > 0)
        return mSongWarning.empty() ? ui::translate("notebot.status.paused")
            : ui::format("notebot.status.paused_warning", mSongWarning);
    if (!mSongWarning.empty())
        return ui::format("notebot.status.ready_warning", mSongWarning);
    return ui::translate("notebot.status.ready_short");
}

} // namespace notebot
