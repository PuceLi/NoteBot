#pragma once

#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/world/level/BlockPos.h"

#include <optional>

class LocalPlayer;
class Actor;
class BlockSource;
class NoteBlockActor;

namespace notebot {

class NoteBlockInteraction {
public:
    struct ModelRotation {
        float bodyYaw;
        float headYaw;
        float pitch;
    };

    static Vec2 calculateRotation(const Vec3& playerPos, const BlockPos& blockPos);

    static void setRenderRotation(LocalPlayer* player, const Vec2& rotation);
    static std::optional<ModelRotation> getRenderRotation(LocalPlayer* player);
    static std::optional<ModelRotation> getLocalModelRotation(
        LocalPlayer* player, ModelRotation previous, ModelRotation current, float frameAlpha);
    static void clearRenderRotation();

    static bool tuneNoteBlock(LocalPlayer* player, const BlockPos& pos, bool swingArm = true);

    static bool playNoteBlock(LocalPlayer* player, const BlockPos& pos, int requiredPitch,
                              bool swingArm, bool rotate);

    static int getNoteBlockPitch(BlockSource& blockSource, const BlockPos& pos);

    static bool isNoteBlock(BlockSource& blockSource, const BlockPos& pos);

    static void recordNoteEvent(const BlockPos& pos, int pitch);
    static uint64_t noteEventSerial();
    static std::optional<int> noteEventPitch(const BlockPos& pos, uint64_t afterSerial);
    static void clearNoteEvents();
};

} // namespace notebot
