#pragma once

#include "NoteData.h"
#include "Config.h"
#include "NoteBlockManager.h"
#include "PlaybackClock.h"
#include <memory>
#include <filesystem>
#include <atomic>
#include <chrono>
#include <optional>
#include <string>
#include <mutex>

namespace notebot {

class NoteBotPlayer {
public:
    struct DisplayState {
        bool hasSong = false;
        bool isPlaying = false;
        bool isPaused = false;
        bool isPreview = false;
        int currentTick = 0;
        int totalTicks = 0;
        std::string songTitle;
        std::string songAuthor;
        std::string status = "No song loaded";
    };

    NoteBotPlayer();
    ~NoteBotPlayer();

    bool loadSong(const std::filesystem::path& filePath);
    bool previewSong(const std::filesystem::path& filePath);
    void play();
    void pause();
    void togglePlayback();
    void stop();
    void requestClearNoteBlocks() noexcept {
        mPendingScanRadius.store(-1, std::memory_order_release);
        mPendingControl.store(ControlRequest::None, std::memory_order_release);
        mClearNoteBlocksRequested.store(true, std::memory_order_release);
    }
    void requestWorldExit() noexcept {
        mPendingScanRadius.store(-1, std::memory_order_release);
        mWorldExitRequested.store(true, std::memory_order_release);
    }
    void tick();

    DisplayState getDisplayState() const;
    bool isPlaying() const;
    bool hasSong() const;
    std::string getStatus() const;
    int getCurrentTick() const { return getDisplayState().currentTick; }
    int getTotalTicks() const { return getDisplayState().totalTicks; }
    std::string getSongTitle() const { return getDisplayState().songTitle; }
    std::string getSongAuthor() const { return getDisplayState().songAuthor; }

    NoteBotConfig& getConfig() { return mConfig; }
    const NoteBotConfig& getConfig() const { return mConfig; }

    NoteBlockManager& getNoteBlockManager() { return mNoteBlockManager; }
    const NoteBlockManager& getNoteBlockManager() const { return mNoteBlockManager; }

    void scanAndMapNoteBlocks(class BlockSource& blockSource, const BlockPos& playerPos,
                              const Vec3& eyePos, int radius);
    void requestScanNearbyNoteBlocks(int radius = 6) noexcept { mPendingScanRadius.store(radius, std::memory_order_release); }

private:
    struct TuneTarget {
        BlockPos pos;
        int targetPitch{};
        int remainingHits{};
        bool awaitingUpdate = false;
        int pitchBefore = -1;
        uint64_t eventSerialBefore = 0;
        int verifyTicks = 0;
        int delay = 0;
        int retryCount = 0;
    };
    enum class Stage { Ready, Tuning, Verifying, Playing, Error };
    enum class ControlRequest { None, Play, Pause, Stop };
    struct DecodeOutcome {
        uint64_t generation = 0;
        bool preview = false;
        std::filesystem::path path;
        std::optional<Song> song;
        std::string error;
    };
    struct DecodeState {
        std::mutex mutex;
        uint64_t latest = 0;
        std::optional<DecodeOutcome> outcome;
    };

    std::optional<Song> mSong;
    std::optional<PlaybackPitches> mPreviewPitches;
    std::vector<uint64> mPreviewSoundHandles;
    std::shared_ptr<DecodeState> mDecodeState;
    mutable std::mutex mDisplayMutex;
    DisplayState mPublishedDisplay;
    bool                mIsPlaying   = false;
    bool                mPreviewMode = false;
    PitchConversion     mAppliedPitchConversion;
    int                 mCurrentTick = 0;
    size_t              mNextChordNote = 0;
    PlaybackClock       mPlaybackClock;
    std::chrono::steady_clock::time_point mNextReadyScanTime{};
    std::chrono::steady_clock::time_point mNextPitchRefreshTime{};
    bool mAutoRefreshNearby = false;
    std::vector<NoteBlockManager::NoteMapping> mTickMappings;
    std::vector<size_t> mPlayedBlocks;
    std::vector<Note> mPreviewChord;
    NoteBotConfig&      mConfig;
    NoteBlockManager    mNoteBlockManager;
    std::atomic<int>    mPendingScanRadius{-1};
    std::atomic<ControlRequest> mPendingControl{ControlRequest::None};
    std::atomic<bool> mClearNoteBlocksRequested{false};
    std::atomic<bool> mWorldExitRequested{false};
    std::atomic<bool> mWorldPaused{false};
    uint64_t mLastSimulationTick = 0;
    bool mHasSimulationTick = false;
    bool mHasWorldPlaybackTick = false;
    std::chrono::steady_clock::time_point mLastSimulationAdvance;
    std::vector<TuneTarget> mTuneTargets;
    Stage mStage = Stage::Ready;
    size_t mTuneIndex = 0;
    int mVerifyDelay = 0;
    int mTunePasses = 0;
    bool mTunePlanReady = false;
    std::string mError;
    std::string mSongWarning;

    void playNotesAtTick(int tick);
    void playPreviewNotesAtTick(int tick);
    void tickInternal();
    void refreshPlaybackOverlay();
    void publishDisplayState();
    std::string composeStatus() const;
    void stopInternal();
    void updatePreviewSounds(bool stopAll);
    void refreshSongWarning();
    void beginTuning();
    void prepareTuneTargets();
    void tickTuning();
    bool refreshTuneTarget(TuneTarget& target, class BlockSource& blockSource);
    bool updateTuneTargets();
    void reset();
    bool queueSong(const std::filesystem::path& filePath, bool preview);
};

} // namespace notebot
