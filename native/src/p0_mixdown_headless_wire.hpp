#pragma once
#include "bridge-collection-ceiling.hpp"
// RE-P0-02 headless Audio Mixdown (Ticket 4): wire grammar and the independent WAV product verifier.
// Pure code, no host calls; compiled unchanged by the standalone contract test.
#include <stdint.h>
#include <string.h>
#include <string>
#include <string_view>
#include "p0_project_lifecycle_wire.hpp"

namespace p0_mixdown_headless_wire {
using p0_project_lifecycle_wire::hexDecode;
using p0_project_lifecycle_wire::parsePid;
using p0_project_lifecycle_wire::parseRoot;

struct StartRequest {
    uint32_t pid = 0;
    uintptr_t root = 0;
    std::string directoryUtf8, stemUtf8;
    unsigned sampleRate = 0;
    int formatId = 0;           // stock sample-format id: 16-bit PCM 2, 24-bit PCM 3, 32-bit float 5
    unsigned bits = 0;
    bool floatFormat = false;
    unsigned channelSerial = 0;
    std::string channelKind;    // the Mixer directory kind string the caller saw for that serial
    double startSeconds = -1, lengthSeconds = 0;
    std::string statusToken;
    uint32_t statusThread = 0;
    // Deploy 21: optional stock export signal path (job+0xb4 enum 0 Wet, 1 Dry, 2 CompleteSignalPath,
    // 3 CompleteSignalPathWithMasterFX); -1 = leave the stock default.
    int signalPath = -1;
};

struct JobRequest { uint32_t pid = 0; unsigned long long job = 0; };

enum class TerminalState { Completed, Failed };

struct Terminal {
    TerminalState state;
    const char* failure;
};

inline Terminal classifyTerminal(int32_t nativeResult, bool targetExists, bool productMatches) {
    // The wrapper's cancellation flag also absorbs an ordinary false from
    // the renderer. No callback has certified that a stop was consumed here.
    if (nativeResult == 0)
        return {TerminalState::Failed, "native_export_returned_stock_cancel_flag_without_verified_stop"};
    if (nativeResult != 1)
        return {TerminalState::Failed, "native_export_refused_arguments"};
    if (!targetExists)
        return {TerminalState::Failed, "no_product_file_at_target"};
    if (!productMatches)
        return {TerminalState::Failed, "product_file_does_not_match_requested_format"};
    return {TerminalState::Completed, nullptr};
}

inline bool parseUnsigned(std::string_view v, unsigned long long max, unsigned long long& out) {
    if (v.empty() || v.size() > 20) return false;
    unsigned long long r = 0;
    for (char c : v) {
        if (c < '0' || c > '9') return false;
        const unsigned d = unsigned(c - '0');
        if (r > (max - d) / 10) return false;
        r = r * 10 + d;
    }
    out = r;
    return true;
}

// Plain decimal seconds: digits, optional '.', up to 9 fractional digits. No exponent, no sign.
inline bool parseSeconds(std::string_view v, double& out) {
    if (v.empty() || v.size() > 24) return false;
    double whole = 0, frac = 0, scale = 1;
    bool dot = false, digit = false;
    unsigned fracDigits = 0;
    for (char c : v) {
        if (c == '.') { if (dot) return false; dot = true; continue; }
        if (c < '0' || c > '9') return false;
        digit = true;
        if (!dot) { whole = whole * 10 + (c - '0'); if (whole > 86400.0 * 24) return false; }
        else { if (++fracDigits > 9) return false; scale /= 10; frac += (c - '0') * scale; }
    }
    if (!digit || v.back() == '.' || v.front() == '.') return false;
    out = whole + frac;
    return true;
}

inline bool kindText(std::string_view v) {
    if (v.empty() || v.size() > 63) return false;
    for (char c : v)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    return true;
}

// start_headless_audio_export:expected_pid=<dec>:expected_root=<hex>:directory_hex=<utf8 hex>
//   :file_stem_hex=<utf8 hex>:sample_rate=<dec>:bit_depth=16|24|32f:channel_serial=<dec>
//   :expected_channel_kind=<kind>:start_seconds=<dec>:length_seconds=<dec>:overwrite=refuse
// An optional status observer needs both :status_token=<32 lowercase hex>:status_thread=<dec>.
// Optional :signal_path=wet|dry|complete|complete_master_fx (deploy 21).
inline const char* parseStart(const char* arg, StartRequest& out) {
    out = StartRequest{};
    if (!arg || !*arg || strlen(arg) > 4 * 32767) return "invalid_audio_export_wire";
    unsigned seen = 0;
    std::string_view rest(arg);
    while (!rest.empty()) {
        const size_t end = rest.find(':');
        const std::string_view item = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        if (end != std::string_view::npos && rest.empty()) return "invalid_audio_export_wire";
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos || eq == 0 || eq + 1 == item.size()) return "invalid_audio_export_wire";
        const std::string_view key = item.substr(0, eq), v = item.substr(eq + 1);
        unsigned bit = 0;
        unsigned long long n = 0;
        if (key == "expected_pid") { bit = 1; if (!parsePid(v, out.pid)) return "invalid_expected_pid"; }
        else if (key == "expected_root") { bit = 2; if (!parseRoot(v, out.root)) return "invalid_expected_root"; }
        else if (key == "directory_hex") { bit = 4; if (!hexDecode(v, out.directoryUtf8)) return "invalid_directory_hex"; }
        else if (key == "file_stem_hex") { bit = 8; if (!hexDecode(v, out.stemUtf8)) return "invalid_file_stem_hex"; }
        else if (key == "sample_rate") {
            bit = 16;
            if (!parseUnsigned(v, 768000, n) || n < 8000) return "invalid_sample_rate";
            out.sampleRate = unsigned(n);
        } else if (key == "bit_depth") {
            bit = 32;
            if (v == "16") { out.formatId = 2; out.bits = 16; }
            else if (v == "24") { out.formatId = 3; out.bits = 24; }
            else if (v == "32f") { out.formatId = 5; out.bits = 32; out.floatFormat = true; }
            // Deploy 33: the other rows of Cubase's own pinned sample-format table (0x5fa8180, rows
            // {format,bits,id,..}: {1,32,4} = 32-bit integer, {2,64,6} = 64-bit float). 8-bit has two rows
            // (ids 1 and 7) whose meaning is unmeasured, so it is not offered.
            else if (v == "32") { out.formatId = 4; out.bits = 32; }
            else if (v == "64f") { out.formatId = 6; out.bits = 64; out.floatFormat = true; }
            else return "bit_depth_must_be_16_24_32_32f_or_64f";
        } else if (key == "channel_serial") {
            bit = 64;
            if (!parseUnsigned(v, 0xffffffffull, n) || !n) return "invalid_channel_serial";
            out.channelSerial = unsigned(n);
        } else if (key == "expected_channel_kind") {
            bit = 128;
            if (!kindText(v)) return "invalid_expected_channel_kind";
            out.channelKind.assign(v.data(), v.size());
        } else if (key == "start_seconds") { bit = 256; if (!parseSeconds(v, out.startSeconds)) return "invalid_start_seconds"; }
        else if (key == "length_seconds") {
            bit = 512;
            if (!parseSeconds(v, out.lengthSeconds) || out.lengthSeconds <= 0) return "invalid_length_seconds";
        } else if (key == "overwrite") { bit = 1024; if (v != "refuse") return "overwrite_policy_only_refuse_supported"; }
        else if (key == "status_token") {
            bit = 2048;
            if (v.size() != 32 || v.find_first_not_of("0123456789abcdef") != v.npos) return "invalid_audio_export_status_token";
            out.statusToken.assign(v.data(), v.size());
        } else if (key == "status_thread") {
            bit = 4096;
            if (!parsePid(v, out.statusThread)) return "invalid_audio_export_status_thread";
        } else if (key == "signal_path") {
            bit = 8192;
            if (v == "wet") out.signalPath = 0;
            else if (v == "dry") out.signalPath = 1;
            else if (v == "complete") out.signalPath = 2;
            else if (v == "complete_master_fx") out.signalPath = 3;
            else return "invalid_audio_export_signal_path";
        }
        else return "unknown_audio_export_key";
        if (seen & bit) return "duplicate_audio_export_key";
        seen |= bit;
    }
    if ((seen & 2047u) != 2047u) return "missing_audio_export_key";
    if (out.statusToken.empty() != (out.statusThread == 0)) return "audio_export_status_token_and_thread_required_together";
    return nullptr;
}

// poll_headless_audio_export / cancel_headless_audio_export: expected_pid=<dec>:job_id=<dec>
inline const char* parseJob(const char* arg, JobRequest& out) {
    out = JobRequest{};
    if (!arg || !*arg || strlen(arg) > 128) return "invalid_audio_export_job_wire";
    unsigned seen = 0;
    std::string_view rest(arg);
    while (!rest.empty()) {
        const size_t end = rest.find(':');
        const std::string_view item = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        if (end != std::string_view::npos && rest.empty()) return "invalid_audio_export_job_wire";
        const size_t eq = item.find('=');
        if (eq == std::string_view::npos || eq == 0 || eq + 1 == item.size()) return "invalid_audio_export_job_wire";
        const std::string_view key = item.substr(0, eq), v = item.substr(eq + 1);
        unsigned bit = 0;
        if (key == "expected_pid") { bit = 1; if (!parsePid(v, out.pid)) return "invalid_expected_pid"; }
        else if (key == "job_id") { bit = 2; if (!parseUnsigned(v, 0xffffffffffffull, out.job) || !out.job) return "invalid_job_id"; }
        else return "unknown_audio_export_job_key";
        if (seen & bit) return "duplicate_audio_export_job_key";
        seen |= bit;
    }
    return seen == 3 ? nullptr : "missing_audio_export_job_key";
}

// Independent RIFF/WAVE structure read of a product file's bytes. Tolerates JUNK/bext/iXML and any
// other chunk; requires one fmt and one data chunk, consistent RIFF length and whole frames.
struct WaveFacts {
    bool riff = false, wave = false, fmt = false, data = false, riffSizeConsistent = false, wholeFrames = false;
    uint16_t formatTag = 0, channels = 0, bits = 0, blockAlign = 0;
    uint32_t sampleRate = 0;
    uint64_t dataBytes = 0, frames = 0;
    bool floatSamples = false, pcmSamples = false;
    bool rf64 = false;   // build 45: RF64/BW64 container (sizes from the ds64 chunk)
    const char* error = "not_read";
};

inline uint32_t le32(const unsigned char* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
inline uint16_t le16(const unsigned char* p) { return uint16_t(p[0] | p[1] << 8); }
inline uint64_t le64(const unsigned char* p) { return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32; }

// R50 (build 46a): the walk reads ONLY the RIFF/RF64 header, the ds64 chunk, the fmt chunk and each chunk's 8-byte
// header, through a bounded positional reader -- never the sample data. The product file is no longer loaded into
// memory on the UI thread (build 45 read up to 4 GiB into a vector). `read(offset, dst, n)` must fill exactly n bytes.
// The chunk walk is bounded by the file size and by the named ceiling kRequestItems chunks (a file with more chunk
// headers than that is refused by name, never walked forever).
template <class Read>
inline WaveFacts readWaveHeaders(Read read, uint64_t size) {
    WaveFacts w;
    unsigned char h[12 + 8 + 28];
    if (size < 12 || !read(0, h, 12)) { w.error = "file_shorter_than_riff_header"; return w; }
    w.rf64 = ! compat_pins::compare(h, "RF64", 4) || ! compat_pins::compare(h, "BW64", 4);
    if ( compat_pins::compare(h, "RIFF", 4) && !w.rf64) { w.error = "not_riff"; return w; }
    w.riff = true;
    if ( compat_pins::compare(h + 8, "WAVE", 4)) { w.error = "not_wave"; return w; }
    w.wave = true;
    uint64_t riffSize = le32(h + 4), ds64Data = 0;
    if (w.rf64) {   // EBU Tech 3306: the first chunk is ds64 {riffSize64, dataSize64, sampleCount64, tableLength, ...}
        if (size < 12 + 8 + 28 || !read(12, h + 12, 8 + 28) ||  compat_pins::compare(h + 12, "ds64", 4) || le32(h + 16) < 28) { w.error = "rf64_ds64_chunk_required"; return w; }
        if (le32(h + 4) != 0xffffffffu) riffSize = le32(h + 4); else riffSize = le64(h + 20);
        ds64Data = le64(h + 28);
    }
    w.riffSizeConsistent = riffSize + 8 == size || riffSize + 9 == size;
    uint64_t at = 12;
    unsigned fmtCount = 0, dataCount = 0;
    size_t walked = 0;
    while (at + 8 <= size) {
        if (++walked > bridge_ceiling::kRequestItems) { w.error = "wave_chunk_count_exceeds_memory_safety_ceiling_" BRIDGE_CEILING_REQUEST_ITEMS_TEXT; return w; }
        unsigned char id[8];
        if (!read(at, id, 8)) { w.error = "chunk_header_unreadable"; return w; }
        uint64_t chunk = le32(id + 4);
        if (w.rf64 && chunk == 0xffffffffu && ! compat_pins::compare(id, "data", 4)) chunk = ds64Data;
        if (chunk > size || at + 8 + chunk > size) {
            if (! compat_pins::compare(id, "data", 4)) { w.error = "data_chunk_truncated"; return w; }
            w.error = "chunk_overruns_file";
            return w;
        }
        if (! compat_pins::compare(id, "fmt ", 4)) {
            ++fmtCount;
            if (chunk < 16) { w.error = "fmt_chunk_too_short"; return w; }
            unsigned char f[40]{};
            const size_t want = chunk >= 40 ? 40 : size_t(chunk);
            if (!read(at + 8, f, want)) { w.error = "fmt_chunk_unreadable"; return w; }
            w.formatTag = le16(f);
            w.channels = le16(f + 2);
            w.sampleRate = le32(f + 4);
            w.blockAlign = le16(f + 12);
            w.bits = le16(f + 14);
            uint16_t effective = w.formatTag;
            if (w.formatTag == 0xfffe) {
                if (chunk < 40) { w.error = "extensible_fmt_too_short"; return w; }
                effective = le16(f + 24);  // SubFormat GUID's first two bytes carry the format code
            }
            w.pcmSamples = effective == 1;
            w.floatSamples = effective == 3;
            w.fmt = true;
        } else if (! compat_pins::compare(id, "data", 4)) {
            ++dataCount;
            w.dataBytes = chunk;
            w.data = true;
        }
        at += 8 + chunk + (chunk & 1);
    }
    if (fmtCount != 1 || dataCount != 1) { w.error = "exactly_one_fmt_and_data_chunk_required"; return w; }
    if (!w.channels || !w.blockAlign || !w.sampleRate || w.blockAlign != w.channels * ((w.bits + 7) / 8)) {
        w.error = "inconsistent_fmt_fields";
        return w;
    }
    w.frames = w.dataBytes / w.blockAlign;
    w.wholeFrames = w.dataBytes % w.blockAlign == 0;
    w.error = !w.riffSizeConsistent ? "riff_size_mismatch" : !w.wholeFrames ? "partial_frame_in_data" : nullptr;
    return w;
}
// In-memory form (contract tests and small buffers): the same walk over a byte array.
inline WaveFacts readWave(const unsigned char* b, size_t size) {
    if (!b) { WaveFacts w; w.error = "file_shorter_than_riff_header"; return w; }
    return readWaveHeaders([&](uint64_t off, unsigned char* dst, size_t n) {
        if (off > size || n > size - off) return false;
        memcpy(dst, b + off, n);
        return true;
    }, size);
}

}  // namespace p0_mixdown_headless_wire
