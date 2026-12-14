#pragma once
#include <unordered_map>

// Used only after an original Undo on the Note Expression receipt.
namespace note_expression_undo {
using note_expression_census::Frame;
using note_expression_census::Point;

struct Proof {
    bool available = false;
    bool ordinaryPartExact = false, fieldsByIdExact = false, parentIdentityExact = false;
    bool rawOrderRestored = false, allowedCrossParameterTieOrder = false;
    bool restored() const {
        return available && ordinaryPartExact && fieldsByIdExact && parentIdentityExact
            && (rawOrderRestored || allowedCrossParameterTieOrder);
    }
};

// A root child's parent is its owning Note. Nested parents are stored as
// traversal indices, so resolve the index against the child's own frame.
static uintptr_t parentId(const Frame& frame, const Point& point, uintptr_t noteId) {
    return point.parent == -1 ? noteId : frame.points[point.parent].id;
}

static bool isTieLeaf(const Point& point) {
    return point.kind == 3 && !point.contents;
}

static Proof assess(const Frame& before, const Frame& current) try {
    using namespace note_expression_census;
    Proof proof;
    if (!before.complete || !current.complete) return proof;
    proof.available = true;
    proof.ordinaryPartExact = midiUnifiedEqual(*before.part, *current.part);
    if (before.notes.size() != current.notes.size() || before.points.size() != current.points.size()) return proof;

    // Captured trees have complete, contiguous per-Note ranges and no duplicate IDs.
    // Comparing ownership in each range also prevents moving a root leaf between Notes.
    NestedFrame projected;
    projected.complete = current.complete;
    projected.notes = current.notes;
    projected.points.reserve(current.points.size());
    bool rawOrder = true, parentsEqual = true, admissibleOrder = true;
    std::unordered_map<uintptr_t, size_t> index;
    std::unordered_map<uint32_t, size_t> lastIndex;
    for (size_t n = 0; n < before.notes.size(); ++n) {
        const auto& note = before.notes[n];
        const auto& now = current.notes[n];
        if (note.id != now.id || note.first != now.first || note.count != now.count) return proof;
        const size_t start = note.first, end = start + note.count;
        index.clear();
        for (size_t i = start; i < end; ++i) {
            if (!index.emplace(current.points[i].id, i).second) return proof;
        }
        // Only a contiguous group of tie leaves can permute. Within that group
        // compare the actual positions of successive leaves of each parameter.
        size_t groupEnd = start;
        size_t groupStart = start;
        for (size_t i = start; i < end; ++i) {
            const auto& expected = before.points[i];
            const auto found = index.find(expected.id);
            if (found == index.end()) return proof;
            const size_t position = found->second;
            const auto& observed = current.points[position];
            rawOrder = rawOrder && position == i;
            parentsEqual = parentsEqual && parentId(before, expected, note.id) == parentId(current, observed, now.id);
            auto point = observed;
            // Parent identity is compared separately; sameNested still compares every payload field.
            point.parent = expected.parent;
            projected.points.push_back(std::move(point));

            if (i == groupEnd) {
                groupStart = i;
                groupEnd = i + 1;
                lastIndex.clear();
                if (isTieLeaf(expected)) {
                    while (groupEnd < end) {
                        const auto& next = before.points[groupEnd];
                        if (!isTieLeaf(next) || next.parent != expected.parent || !bits(expected.native, next.native)) break;
                        ++groupEnd;
                    }
                }
            }
            if (position < groupStart || position >= groupEnd) admissibleOrder = false;
            if (position != i && (!isTieLeaf(observed) || !bits(expected.native, observed.native)
                                  || expected.nativeParameter != observed.nativeParameter)) admissibleOrder = false;
            auto previous = lastIndex.find(expected.nativeParameter);
            if (previous != lastIndex.end() && previous->second >= position) admissibleOrder = false;
            lastIndex[expected.nativeParameter] = position;
        }
    }
    proof.rawOrderRestored = rawOrder;
    proof.parentIdentityExact = parentsEqual;
    proof.fieldsByIdExact = parentsEqual && sameNested(before, projected);
    proof.allowedCrossParameterTieOrder = !rawOrder && parentsEqual && admissibleOrder;
    return proof;
} catch (const std::bad_alloc&) {
    return {};
} catch (const std::length_error&) {
    return {};
}

static void emit(FILE* f, const Proof& proof, bool restored) {
    const auto fact = [&](bool value) { return !proof.available ? "null" : value ? "true" : "false"; };
    fprintf(f, ",\"receipt_released\":%s,\"ordinary_Part_restored\":%s,\"fields_by_id_restored\":%s,"
               "\"parent_identities_restored\":%s,\"raw_order_restored\":%s,"
               "\"cross_parameter_same_parent_native_onset_only\":%s,"
               "\"restoration_scope\":\"NE_fields_and_curves_by_ID_with_same_parameter_order\","
               "\"playback_order_equivalence\":\"unassessed\"",
            restored ? "true" : "false", fact(proof.ordinaryPartExact), fact(proof.fieldsByIdExact),
            fact(proof.parentIdentityExact), fact(proof.rawOrderRestored), fact(proof.allowedCrossParameterTieOrder));
}
}
