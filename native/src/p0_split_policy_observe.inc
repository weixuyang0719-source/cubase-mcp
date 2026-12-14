#include "p0_split_policy_core.hpp"

namespace p0_split {
static bool readOrdinaryNotes(const part_endpoint_batch::DynamicTarget& target,
                              const unsigned char* host, Notes& notes) {
    const auto& readback = target.first;
    if (!readback.complete) return false;
    const auto& all = readback.frame->part.all;
    if (all.read.count < 0 || readback.events.size() != static_cast<size_t>(all.read.count))
        return false;
    auto nested = note_expression_census::captureNestedForRows(target.find, host, all.read);
    // d40 live (build 42): controller (CC) rows are carried across the split (the census covers Note rows only)
    size_t noteRows = 0;
    for (size_t i = 0; i < readback.events.size(); ++i) noteRows += all.read.rows[i].vtableMatchesNoteClass;
    if (!nested.complete || !nested.points.empty() || nested.notes.size() != noteRows) return false;

    Notes observed;
    observed.reserve(readback.events.size());
    size_t noteIndex = 0;
    for (size_t i = 0; i < readback.events.size(); ++i) {
        const auto& row = all.read.rows[i];
        const auto& event = readback.events[i];
        if (!row.vtableMatchesNoteClass) {
            const auto* cc = midiUnifiedExtra(all, row.eventId);
            const auto* curve = ccEnvelopeFind(all, row.eventId);
            if (!cc || cc->kind != MidiUnifiedCC || !row.isController || !row.controllerValuesRead || event.id != row.eventId ||
                event.durationApplicable || !curve || !std::isfinite(event.start.endpoint.scalar)) return false;
            Note point;
            point.start = point.end = event.start.endpoint.scalar;
            point.channel = cc->channel;
            point.kind = 1;
            point.controller = row.controller;
            point.controllerValue = row.controllerNormalized;
            point.curveKind = curve->kind;
            if (curve->kind == 1) memcpy(point.curve, curve->xyw, sizeof(point.curve));
            observed.push_back(point);
            continue;
        }
        if (noteIndex >= nested.notes.size()) return false;
        const auto& extras = nested.notes[noteIndex++];
        if (extras.id != row.eventId || extras.count || !extras.complete ||
            !note_expression_census::confirmedEmptyAttributes(extras.attributeFrame) ||
            !event.durationApplicable || event.id != row.eventId || !row.valuesRead) return false;
        const auto* value = midiUnifiedExtra(all, row.eventId);
        bool muted = false;
        if (!value || value->kind != MidiUnifiedNote || value->releaseByte < 0 ||
            !p0_midi_split_policy::ordinaryNotePrimary(host, (void*)(row.eventId - 0x20)) ||
            !readMidiNoteMute((BridgeUnknown*)row.eventId, host, muted)) return false;
        Note note;
        note.start = event.start.endpoint.scalar; note.end = event.end.endpoint.scalar; note.pitch = row.pitch;
        note.channel = value->channel; note.attack = row.velocity; note.release = value->releaseVelocity;
        note.releaseByte = value->releaseByte; note.attackNormalized = row.velocityNormalized;
        note.releaseNormalized = value->releaseNorm; note.muted = muted;
        observed.push_back(note);
    }
    std::sort(observed.begin(), observed.end());
    notes = std::move(observed);
    return true;
}

static bool detachedFrame(BridgeUnknown*, const unsigned char* host,
                          part_endpoint_batch::DynamicTarget& target, DynamicNormalLeftFrame& out) {
    auto& find = target.find;
    const char* error = nullptr;
    return midiDynamicPartSnapshotResolved(find.event, find.parentContext, find.partContext, host,
                out.part.all, &error) && finishDynamicPartProtection(target.part, host, out.part)
        && captureDynamicNormalLeftGeometryResolved(find.event, find.parentContext, find.partContext, host, out, true);
}
}
