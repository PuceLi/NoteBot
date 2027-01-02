#include "NoteBlockInteraction.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/NoteBlock.h"
#include "mc/world/level/block/actor/NoteBlockActor.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/ChunkPos.h"
#include "mc/world/actor/ActorSwingSource.h"
#include "mc/world/gamemode/GameMode.h"
#include "mc/world/item/HandSlot.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <unordered_map>

namespace notebot {

namespace {
struct NoteEvent {
    int pitch = -1;
    uint64_t serial = 0;
};
struct PosKey {
    int x, y, z;
    bool operator==(const PosKey&) const = default;
};
struct PosKeyHash {
    size_t operator()(const PosKey& pos) const {
        return std::hash<int>{}(pos.x) ^ (std::hash<int>{}(pos.y) << 1)
            ^ (std::hash<int>{}(pos.z) << 2);
    }
};
PosKey key(const BlockPos& pos) { return {pos.x, pos.y, pos.z}; }
std::mutex noteEventsMutex;
std::unordered_map<PosKey, NoteEvent, PosKeyHash> noteEvents;
uint64_t lastNoteEventSerial = 0;
std::mutex renderRotationMutex;
LocalPlayer* renderRotationPlayer = nullptr;
Vec2 renderRotation{};
constexpr auto rotationTargetInterval = std::chrono::milliseconds(250);
constexpr auto renderRotationHold = std::chrono::milliseconds(250);
std::chrono::steady_clock::time_point nextRotationTargetUpdate{};
std::chrono::steady_clock::time_point renderRotationExpires{};
std::chrono::steady_clock::time_point lastRotationUpdate{};
float smoothedBodyYaw = 0.0f;
float smoothedHeadYaw = 0.0f;
float smoothedPitch = 0.0f;
bool hasSmoothedRotation = false;

float approachPitch(float current, float target, float maxStep) {
    const float difference = target - current;
    if (std::abs(difference) <= maxStep) return target;
    return current + std::copysign(maxStep, difference);
}

float wrapYaw(float yaw) {
    while (yaw <= -180.0f) yaw += 360.0f;
    while (yaw > 180.0f) yaw -= 360.0f;
    return yaw;
}

float approachYaw(float current, float target, float maxStep) {
    const float difference = wrapYaw(target - current);
    if (std::abs(difference) <= maxStep) return wrapYaw(target);
    return wrapYaw(current + std::copysign(maxStep, difference));
}

struct YawSpring {
    float yaw;
    float velocity = 0.0f;

    void advance(float delta, float response, float seconds) {
        // Exact critically damped step. Keep angular velocity when the next note changes direction.
        const float slope = velocity - response * delta;
        const float decay = std::exp(-response * seconds);
        yaw = wrapYaw(yaw + delta + (slope * seconds - delta) * decay);
        velocity = (velocity - response * slope * seconds) * decay;
    }
};

struct LocalTurn {
    LocalPlayer* player;
    YawSpring body;
    YawSpring head;
    std::chrono::steady_clock::time_point lastFrame;
};
std::optional<LocalTurn> localTurn;

}

void NoteBlockInteraction::recordNoteEvent(const BlockPos& pos, int pitch) {
    if (pitch < 0 || pitch >= 25) return;
    std::lock_guard lock(noteEventsMutex);
    ++lastNoteEventSerial;
    if (noteEvents.size() > 4096) noteEvents.clear();
    noteEvents[key(pos)] = {pitch, lastNoteEventSerial};
}

uint64_t NoteBlockInteraction::noteEventSerial() {
    std::lock_guard lock(noteEventsMutex);
    return lastNoteEventSerial;
}

std::optional<int> NoteBlockInteraction::noteEventPitch(const BlockPos& pos, uint64_t afterSerial) {
    std::lock_guard lock(noteEventsMutex);
    const auto found = noteEvents.find(key(pos));
    if (found == noteEvents.end() || found->second.serial <= afterSerial) return std::nullopt;
    return found->second.pitch;
}

void NoteBlockInteraction::clearNoteEvents() {
    std::lock_guard lock(noteEventsMutex);
    noteEvents.clear();
    ++lastNoteEventSerial;
}

Vec2 NoteBlockInteraction::calculateRotation(const Vec3& playerPos, const BlockPos& blockPos) {
    Vec3 blockCenter = blockPos.center();
    Vec3 diff = blockCenter - playerPos;

    float horizontalDist = std::sqrt(diff.x * diff.x + diff.z * diff.z);
    float yaw = std::atan2(diff.z, diff.x) * 180.0f / 3.14159265f - 90.0f;
    float pitch = -std::atan2(diff.y, horizontalDist) * 180.0f / 3.14159265f;

    while (yaw < -180.0f) yaw += 360.0f;
    while (yaw > 180.0f) yaw -= 360.0f;

    pitch = std::clamp(pitch, -90.0f, 90.0f);

    return Vec2{pitch, yaw};
}

void NoteBlockInteraction::setRenderRotation(LocalPlayer* player, const Vec2& rotation) {
    if (!player) return;
    std::lock_guard lock(renderRotationMutex);
    const auto now = std::chrono::steady_clock::now();
    if (renderRotationPlayer != player) {
        hasSmoothedRotation = false;
        nextRotationTargetUpdate = {};
    }
    renderRotationPlayer = player;
    if (now >= nextRotationTargetUpdate) {
        renderRotation = rotation;
        nextRotationTargetUpdate = now + rotationTargetInterval;
    }
    // Hold the model's current turn briefly after each note without changing the camera angles used for the player's view
    renderRotationExpires = now + renderRotationHold;
}

static std::optional<NoteBlockInteraction::ModelRotation> updateRenderRotation(LocalPlayer* player) {
    if (!renderRotationPlayer) return std::nullopt;
    if (player != renderRotationPlayer) {
        renderRotationPlayer = nullptr;
        hasSmoothedRotation = false;
        return std::nullopt;
    }
    const auto now = std::chrono::steady_clock::now();
    // The actor yaw is the player's real camera orientation.
    const float nativeBodyYaw = player->getRotation().y;
    const float nativeHeadYaw = nativeBodyYaw;
    const float nativePitch = player->getRotation().x;
    if (!hasSmoothedRotation) {
        smoothedBodyYaw = nativeBodyYaw;
        smoothedHeadYaw = nativeHeadYaw;
        smoothedPitch = nativePitch;
        lastRotationUpdate = now;
        hasSmoothedRotation = true;
    }

    const float elapsed = std::clamp(
        std::chrono::duration<float>(now - lastRotationUpdate).count(), 0.0f, 0.1f);
    lastRotationUpdate = now;

    float bodyTarget = renderRotation.y;
    float headTarget = renderRotation.y;
    float pitchTarget = renderRotation.x;
    if (now >= renderRotationExpires) {
        bodyTarget = nativeBodyYaw;
        headTarget = nativeHeadYaw;
        pitchTarget = nativePitch;
    }

    // Limit angular speed and always take the shortest path, so rapid changes
    // between note blocks cannot snap the model back and forth.
    smoothedBodyYaw = approachYaw(smoothedBodyYaw, bodyTarget, 360.0f * elapsed);
    smoothedHeadYaw = approachYaw(smoothedHeadYaw, headTarget, 540.0f * elapsed);
    smoothedPitch = approachPitch(smoothedPitch, pitchTarget, 360.0f * elapsed);
    if (now >= renderRotationExpires &&
        std::abs(wrapYaw(nativeBodyYaw - smoothedBodyYaw)) < 1.0f &&
        std::abs(wrapYaw(nativeHeadYaw - smoothedHeadYaw)) < 1.0f &&
        std::abs(nativePitch - smoothedPitch) < 1.0f) {
        // Relinquish the model override once it has returned to the player's
        // actual yaw, rather than reading back our previous model update.
        renderRotationPlayer = nullptr;
        hasSmoothedRotation = false;
        return std::nullopt;
    }
    return NoteBlockInteraction::ModelRotation{smoothedBodyYaw, smoothedHeadYaw, smoothedPitch};
}

std::optional<NoteBlockInteraction::ModelRotation> NoteBlockInteraction::getRenderRotation(LocalPlayer* player) {
    std::lock_guard lock(renderRotationMutex);
    return updateRenderRotation(player);
}

std::optional<NoteBlockInteraction::ModelRotation> NoteBlockInteraction::getLocalModelRotation(
    LocalPlayer* player, ModelRotation previous, ModelRotation current, float frameAlpha) {
    std::lock_guard lock(renderRotationMutex);
    // Sample the existing turn at the same cadence as before. Only the model uses the springs.
    const auto pose = updateRenderRotation(player);
    const auto now = std::chrono::steady_clock::now();
    if (localTurn && (localTurn->player != player || now - localTurn->lastFrame > renderRotationHold)) {
        localTurn.reset();
    }
    if (!pose && !localTurn) return std::nullopt;
    constexpr float returnSeconds = 0.40f;
    const float returning = std::chrono::duration<float>(now - renderRotationExpires).count();
    if (returning >= returnSeconds) {
        localTurn.reset();
        return std::nullopt;
    }

    auto interpolate = [](float from, float to, float fraction) {
        return wrapYaw(from + wrapYaw(to - from) * fraction);
    };
    const float nativeBody = interpolate(previous.bodyYaw, current.bodyYaw, frameAlpha);
    const float nativeHead = interpolate(previous.headYaw, current.headYaw, frameAlpha);
    if (!localTurn) localTurn = LocalTurn{player, {nativeBody}, {nativeHead}, now};
    auto& turn = *localTurn;
    const float seconds = std::clamp(std::chrono::duration<float>(now - turn.lastFrame).count(), 0.0f, 0.1f);
    turn.lastFrame = now;

    // Keep both joints on the same turning arc, including when facing almost directly behind.
    const bool tracking = pose && returning < 0.0f;
    const float headDelta = wrapYaw((tracking ? pose->headYaw : nativeHead) - turn.head.yaw);
    const float bodyOffset = tracking ? 0.0f : wrapYaw(nativeBody - nativeHead);
    const float bodyDelta = headDelta + wrapYaw(turn.head.yaw - turn.body.yaw) + bodyOffset;
    turn.head.advance(headDelta, tracking ? 36.0f : 14.0f, seconds);
    turn.body.advance(bodyDelta, tracking ? 16.0f : 11.5f, seconds);

    // Hand the last part of the turn back to the live walking animation, even while moving.
    if (returning > 0.25f) {
        const float weight = std::min(1.0f, seconds / (returnSeconds - returning));
        turn.body.yaw = interpolate(turn.body.yaw, nativeBody, weight);
        turn.head.yaw = interpolate(turn.head.yaw, nativeHead, weight);
    }
    return ModelRotation{turn.body.yaw, turn.head.yaw, pose ? pose->pitch : current.pitch};
}

void NoteBlockInteraction::clearRenderRotation() {
    std::lock_guard lock(renderRotationMutex);
    localTurn.reset();
    renderRotationPlayer = nullptr;
    nextRotationTargetUpdate = {};
    renderRotationExpires = {};
    hasSmoothedRotation = false;
    smoothedPitch = 0.0f;
}

bool NoteBlockInteraction::tuneNoteBlock(LocalPlayer* player, const BlockPos& pos, bool swingArm) {
    if (!player) return false;

    BlockSource& blockSource = player->getDimensionBlockSource();

    // 检查是否是音符盒
    if (!isNoteBlock(blockSource, pos)) return false;

    if (!player->mGameMode) return false;
    if (!player->mGameMode->buildBlock(pos, 1, HandSlot::Mainhand, false)) return false;

    // 挥手
    if (swingArm) {
        player->swing(ActorSwingSource::Interact, HandSlot::Mainhand);
    }

    return true;
}

static int pitchInLoadedChunk(BlockSource& blockSource, const BlockPos& pos) {
    auto* blockActor = blockSource.getBlockEntity(pos);
    if (!blockActor || blockActor->getType() != BlockActorType::Music) return -1;

    if (const auto eventPitch = NoteBlockInteraction::noteEventPitch(pos, 0)) return *eventPitch;
    return static_cast<const NoteBlockActor*>(blockActor)->mNote;
}

bool NoteBlockInteraction::playNoteBlock(LocalPlayer* player, const BlockPos& pos, int requiredPitch,
                                         bool swingArm, bool rotate) {
    if (!player || !player->mGameMode || !player->mGameMode->mMessenger) return false;
    auto& blockSource = player->getDimensionBlockSource();
    if (!isNoteBlock(blockSource, pos) || pitchInLoadedChunk(blockSource, pos) != requiredPitch)
        return false;

    if (rotate) setRenderRotation(player, calculateRotation(player->getPosition(), pos));
    auto* messenger = player->mGameMode->mMessenger.get();
    messenger->sendStartDestroyBlock(pos, 0);
    messenger->sendStopDestroyBlock(pos, 0.0f);

    // 挥手
    if (swingArm) {
        player->swing(ActorSwingSource::Attack, HandSlot::Mainhand);
    }

    return true;
}

int NoteBlockInteraction::getNoteBlockPitch(BlockSource& blockSource, const BlockPos& pos) {
    if (!blockSource.hasChunk(ChunkPos(pos), false)) return -1;
    return pitchInLoadedChunk(blockSource, pos);
}

bool NoteBlockInteraction::isNoteBlock(BlockSource& blockSource, const BlockPos& pos) {
    if (!blockSource.hasChunk(ChunkPos(pos), false)) return false;
    const Block& block = blockSource.getBlock(pos);
    const auto& name = block.getTypeName();
    return name == "minecraft:noteblock" || name == "minecraft:note_block";
}

} // namespace notebot
