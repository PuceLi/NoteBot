#include "NoteData.h"

#include <cstdlib>

namespace notebot {

PlaybackPitches::PlaybackPitches(const Song& song, PitchConversion settings) : conversion(settings) {
    if (conversion.mode != PitchMode::ShiftOctaves && conversion.mode != PitchMode::ShiftSemitones) return;

    // Count repeated notes so each occurrence contributes to the choice of shift.
    std::unordered_map<int, std::map<int, size_t>> layerPitches;
    for (const auto& [tick, note] : song.notesMap) {
        if (!note.customInstrument) ++layerPitches[note.sourceLayer][note.noteLevel];
    }

    const int step = conversion.mode == PitchMode::ShiftOctaves ? 12 : 1;
    for (const auto& [layer, pitches] : layerPitches) {
        int bestOffset = 0;
        size_t bestCount = 0;
        for (int offset = -60; offset <= 60; offset += step) {
            size_t inRange = 0;
            for (auto it = pitches.lower_bound(-offset); it != pitches.end() && it->first <= 24 - offset; ++it) {
                inRange += it->second;
            }
            if (inRange > bestCount || (inRange == bestCount && std::abs(offset) < std::abs(bestOffset))) {
                bestCount = inRange;
                bestOffset = offset;
            }
        }
        layerOffsets.emplace(layer, bestOffset);
    }
}

int PlaybackPitches::pitchFor(const Note& note) const {
    int pitch = note.noteLevel;
    if (note.customInstrument || conversion.mode == PitchMode::Off) return pitch;
    if (const auto it = layerOffsets.find(note.sourceLayer); it != layerOffsets.end()) pitch += it->second;
    if (conversion.mode == PitchMode::FoldNotes || conversion.foldRemaining) {
        pitch = transposeNoteBlockPitch(pitch);
    }
    return pitch;
}

} // namespace notebot
