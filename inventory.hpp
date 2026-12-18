#pragma once
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace fm {
namespace fs = std::filesystem;
using Cash = long long;
struct Fish { float weight; Cash price; };
inline constexpr Cash walletLimit = 1'000'000;  // Retain the previous build's limit.
inline constexpr size_t maxStock = 100'000;

inline std::optional<Fish> quote(float lb) {
    if (!(lb > 0.01f && lb < 500.f)) return {};
    const int base = lb < 1 ? 8 : lb < 5 ? 18 : lb < 15 ? 35 : lb < 30 ? 55 : 80;
    // New catches are worth at least $1 (L4); historical saved rows
    // are never repriced, including old $0 rows.
    return Fish{lb, std::max<Cash>(1, std::llround(2. * base * std::pow(double(lb), 1.15)))};
}

// --- small helpers -------------------------------------------------------

inline uint32_t crc32(const char* data, size_t size) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= static_cast<unsigned char>(data[i]);
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xFFFFFFFFu;
}
inline uint32_t crc32(const std::string& s) { return crc32(s.data(), s.size()); }

// FNV-1a 64 over the exact inventory bytes (H5). Incremental: pass the
// previous digest to extend it over appended records.
inline uint64_t digestBytes(const char* data, size_t size,
                            uint64_t digest = 1469598103934665603ull) {
    for (size_t i = 0; i < size; ++i) {
        digest ^= static_cast<unsigned char>(data[i]);
        digest *= 1099511628211ull;
    }
    return digest;
}
inline uint64_t digestBytes(const std::string& s,
                            uint64_t digest = 1469598103934665603ull) {
    return digestBytes(s.data(), s.size(), digest);
}

inline std::string hex8(uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%08x", v);
    return buf;
}
inline std::string weightText(float w) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(4) << w;
    return out.str();
}
inline std::string rowText(Fish f) {
    return weightText(f.weight) + " " + std::to_string(f.price);
}
inline bool validFish(Fish f) {
    return f.weight >= .01f && f.weight <= 500.f && std::isfinite(f.weight)
        && f.price >= 0 && f.price <= walletLimit;
}

// Reads a whole file. Returns false on any error (missing included);
// callers that must distinguish absence check existence first.
inline bool readBytes(const fs::path& file, std::string& contents) {
    HANDLE h = CreateFileW(file.wstring().c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart >= 0
           && size.QuadPart <= 16 * 1024 * 1024;
    if (ok) {
        contents.resize(static_cast<size_t>(size.QuadPart));
        size_t done = 0;
        while (ok && done < contents.size()) {
            DWORD got = 0;
            ok = ReadFile(h, contents.data() + done,
                          static_cast<DWORD>(contents.size() - done), &got, nullptr)
              && got > 0;
            done += got;
        }
    }
    CloseHandle(h);
    return ok;
}

inline std::optional<unsigned long long> fileSize(const fs::path& file) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(file.wstring().c_str(), GetFileExInfoStandard, &data)) return {};
    return (static_cast<unsigned long long>(data.nFileSizeHigh) << 32)
         | data.nFileSizeLow;
}

// Existence with the error kept separate: "absent" and "could not tell"
// must never collapse into one answer (finding 15).
enum class Presence { present, absent, error };
inline Presence presence(const fs::path& file) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(file.wstring().c_str(), GetFileExInfoStandard, &data))
        return Presence::present;
    const DWORD e = GetLastError();
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return Presence::absent;
    return Presence::error;
}

// Unique temp name per transaction so concurrent/leftover temps can
// never be clobbered or mistaken for ours (finding 13).
inline fs::path uniqueTempPath(const fs::path& file) {
    static std::atomic<unsigned long long> counter{0};
    const auto n = counter.fetch_add(1);
    return fs::path(file.wstring() + L".tmp-"
        + std::to_wstring(GetCurrentProcessId()) + L"-"
        + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(n));
}

// Atomic whole-file replacement via a unique temp + write-through rename.
// Used for snapshots/migration only; catches append (finding 12).
// Write data to a fresh unique temp beside file; returns its path or
// empty. Snapshot replacement stages through this so the pinned
// inventory is only unpinned for the final rename (H5).
inline fs::path writeTempFile(const fs::path& file, const std::string& data) {
    for (int attempt = 0; attempt < 8; ++attempt) {
        const auto temp = uniqueTempPath(file);
        HANDLE h = CreateFileW(temp.wstring().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_EXISTS) continue;
            return {};
        }
        DWORD written = 0;
        bool ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()),
                            &written, nullptr)
               && written == data.size() && FlushFileBuffers(h);
        ok = CloseHandle(h) && ok;
        if (!ok) { DeleteFileW(temp.wstring().c_str()); return {}; }
        return temp;
    }
    return {};
}
inline bool replaceFile(const fs::path& file, const std::string& data) {
    const auto temp = writeTempFile(file, data);
    if (temp.empty()) return false;
    if (!MoveFileExW(temp.wstring().c_str(), file.wstring().c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.wstring().c_str());
        return false;
    }
    return true;
}

// First free "<file>.bak", "<file>.bak.1", ... so a migration backup
// never overwrites an earlier one.
inline fs::path backupPath(const fs::path& file) {
    for (int i = 0; i < 1000; ++i) {
        auto candidate = fs::path(file.wstring() + L".bak"
            + (i ? L"." + std::to_wstring(i) : std::wstring()));
        if (presence(candidate) == Presence::absent) return candidate;
    }
    return {};
}
inline bool writeNewFile(const fs::path& file, const std::string& data) {
    HANDLE h = CreateFileW(file.wstring().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()),
                        &written, nullptr)
           && written == data.size() && FlushFileBuffers(h);
    return CloseHandle(h) && ok;
}

// --- inventory file selection / legacy migration (finding 15) ------------

enum class InventoryChoice { current, migrateLegacy, error };
struct InventorySelection {
    InventoryChoice choice = InventoryChoice::error;
    fs::path path;    // file to open (current name in both success cases)
    fs::path legacy;  // set only for migrateLegacy
    bool legacyIgnored = false;  // both files exist: current wins, legacy left alone
};

// Pure decision, existence injected so it is unit-testable. A failed
// existence check is an error, never "absent".
inline InventorySelection selectInventory(const fs::path& parent,
                                          Presence current, Presence legacy) {
    InventorySelection sel;
    sel.path = parent / L"fish-inventory.txt";
    sel.legacy = parent / L"fish-cooler.txt";
    if (current == Presence::error || legacy == Presence::error) return sel;
    if (current == Presence::present) {
        sel.choice = InventoryChoice::current;
        sel.legacyIgnored = legacy == Presence::present;
        return sel;
    }
    if (legacy == Presence::present) {
        sel.choice = InventoryChoice::migrateLegacy;
        return sel;
    }
    sel.choice = InventoryChoice::current;  // brand new inventory
    return sel;
}
inline InventorySelection selectInventory(const fs::path& parent) {
    return selectInventory(parent,
        presence(parent / L"fish-inventory.txt"),
        presence(parent / L"fish-cooler.txt"));
}
// Persisted one-time migration decision (L3): once this marker exists
// the legacy name is retired forever, so deleting fish-inventory.txt
// later can never resurrect fish-cooler.txt stock.
inline fs::path migrationMarkerPath(const fs::path& parent) {
    return parent / L"fish-inventory.txt.migrated";
}
inline InventorySelection selectInventory(const fs::path& parent,
                                          Presence current, Presence legacy,
                                          bool legacyRetired) {
    if (!legacyRetired) return selectInventory(parent, current, legacy);
    InventorySelection sel;
    sel.path = parent / L"fish-inventory.txt";
    sel.legacy = parent / L"fish-cooler.txt";
    if (current == Presence::error || legacy == Presence::error) return sel;
    sel.choice = InventoryChoice::current;  // new file if absent; never legacy
    sel.legacyIgnored = legacy == Presence::present;
    return sel;
}

// Explicit one-way migration: back the legacy bytes up, then rename the
// legacy file onto the current name (no replace). Afterwards the legacy
// name is gone, so deleting the current file later cannot reactivate
// stale stock. On any failure the legacy file is left intact.
inline bool migrateLegacyFile(const fs::path& legacy, const fs::path& current,
                              std::string& note) {
    std::string raw;
    if (!readBytes(legacy, raw)) { note = "legacy inventory unreadable"; return false; }
    const auto backup = backupPath(legacy);
    if (backup.empty() || !writeNewFile(backup, raw)) {
        note = "could not back up legacy inventory";
        return false;
    }
    if (!MoveFileExW(legacy.wstring().c_str(), current.wstring().c_str(), MOVEFILE_WRITE_THROUGH)) {
        note = "could not rename legacy inventory (backup kept)";
        return false;
    }
    note = "migrated legacy fish-cooler.txt to fish-inventory.txt; backup beside it";
    return true;
}

// --- file format ---------------------------------------------------------
//
// v3 (current): a header, an optional checksummed snapshot, then an
// append-only journal. Catches append one checksummed record each
// (O(1) disk work, finding 12); sales append S (pending, before the
// wallet credit) and C (commit, after it). Compaction rewrites the
// snapshot atomically and drops the journal; it runs at startup or
// while suspended, never on a catch/sale tick.
//
//   #fish-market v3
//   #snapshot <count> <sum> <crc32 of row lines>
//   <weight> <price>            (count rows)
//   #end
//   + <weight> <price> <crc>    journal: catch banked
//   S <before> <amount> <count> <crc>   journal: sale pending
//   C <amount> <count> <crc>    journal: sale committed (drop first count rows)
//
// A final journal line without its newline is a torn append (H6). Only
// a complete, checksum-valid '+' catch is recovered, after a byte-exact
// backup, by appending the missing newline; a torn 'S'/'C' locks as an
// unsettled sale and any other tail is corruption. Unvalidated bytes
// are never truncated. Anything else malformed, a zero-byte
// file, or a snapshot whose count/sum/crc disagree is corruption: the
// file is preserved untouched and the inventory refuses to open.
// Legacy v2/plain files parse strictly (final newline required, so a
// cut-off row cannot load at a truncated price) and are migrated to v3
// with a byte-exact backup on first open. Old prices are never repriced.

enum class OpenError {
    none, lockedByOther, corrupt, pendingSale, ioError, conflict
};
enum class KeepResult { added, failedClean, uncertain, unavailable };
enum class Sale {
    paid,           // credited and commit record durable
    paidUnrecorded, // credited, commit record could not be saved: locked
    unavailable, full, diskError, uncertain, conflict
};
struct Batch { size_t count = 0; Cash amount = 0;
               bool operator==(const Batch&) const = default; };

struct Parsed {
    bool ok = false;
    OpenError error = OpenError::corrupt;
    bool legacy = false;
    std::vector<Fish> stock;
    Cash sum = 0;
    size_t journalEntries = 0;
    size_t journalBytes = 0;  // bytes after the snapshot (M13 trigger)
    size_t validBytes = 0;
    bool recoveredTail = false;  // complete '+' record missing only '\n' (H6)
};

inline bool parseRow(const std::string& line, Fish& f) {
    std::istringstream row(line);
    row.imbue(std::locale::classic());
    char extra;
    if (!(row >> f.weight >> f.price) || (row >> extra)) return false;
    // Canonical weight token only ("1.5245"), so partial tokens such as
    // "1.52" from a cut-off write cannot parse as a different fish.
    const auto split = line.find(' ');
    if (split == std::string::npos) return false;
    if (line.substr(0, split) != weightText(f.weight)) return false;
    if (line.substr(split + 1) != std::to_string(f.price)) return false;
    return validFish(f);
}

inline std::vector<std::string> splitLines(const std::string& data, bool& endsNewline) {
    std::vector<std::string> lines;
    size_t start = 0;
    endsNewline = !data.empty() && data.back() == '\n';
    while (start < data.size()) {
        const auto nl = data.find('\n', start);
        if (nl == std::string::npos) { lines.push_back(data.substr(start)); break; }
        lines.push_back(data.substr(start, nl - start));
        start = nl + 1;
    }
    for (auto& line : lines)
        if (!line.empty() && line.back() == '\r') line.pop_back();
    return lines;
}

inline Parsed parseInventoryStrict(const std::string& data) {
    Parsed out;
    if (data.empty() || data.find('\0') != std::string::npos) return out;
    bool endsNewline = false;
    auto lines = splitLines(data, endsNewline);
    if (lines.empty()) return out;

    auto addRow = [&](Fish f) {
        if (out.stock.size() >= maxStock) return false;
        out.stock.push_back(f);
        out.sum += f.price;
        return true;
    };

    if (lines[0] != "#fish-market v3") {
        // Legacy v2 or plain rows. No integrity data exists, so require
        // the final newline our writer always produced.
        if (!endsNewline) return out;
        out.legacy = true;
        size_t i = 0;
        if (lines[0] == "#fish-market v2") {
            i = 1;
            if (i < lines.size() && lines[i].rfind("#sale ", 0) == 0) {
                out.error = OpenError::pendingSale;
                return out;
            }
        }
        for (; i < lines.size(); ++i) {
            Fish f{};
            if (!parseRow(lines[i], f) || !addRow(f)) return out;
        }
        if (out.stock.empty() && lines[0] != "#fish-market v2") return out;
        out.ok = true;
        out.error = OpenError::none;
        out.validBytes = data.size();
        return out;
    }

    // v3 strict: the final newline is required here; parseInventory
    // handles the one recoverable missing-newline case (H6).
    if (!endsNewline) return out;
    const size_t lineCount = lines.size();
    out.validBytes = data.size();

    size_t i = 1;
    bool sawSnapshot = false;
    if (i < lineCount && lines[i].rfind("#snapshot ", 0) == 0) {
        sawSnapshot = true;
        std::istringstream head(lines[i]);
        std::string tag, crcText;
        size_t count = 0;
        Cash sum = 0;
        char extra;
        if (!(head >> tag >> count >> sum >> crcText) || (head >> extra)
            || count > maxStock || sum < 0) return out;
        ++i;
        std::string rows;
        Cash actual = 0;
        for (size_t r = 0; r < count; ++r, ++i) {
            if (i >= lineCount) return out;
            Fish f{};
            if (!parseRow(lines[i], f) || !addRow(f)) return out;
            rows += lines[i];
            rows += '\n';
            actual += f.price;
        }
        if (actual != sum || hex8(crc32(rows)) != crcText) return out;
        if (i >= lineCount || lines[i] != "#end") return out;
        ++i;
    }
    bool pending = false;
    Cash pendingAmount = 0;
    size_t pendingCount = 0;
    for (; i < lineCount; ++i) {
        const std::string& line = lines[i];
        const auto split = line.rfind(' ');
        if (split == std::string::npos) return out;
        const std::string body = line.substr(0, split);
        if (hex8(crc32(body)) != line.substr(split + 1)) return out;
        std::istringstream rec(body);
        rec.imbue(std::locale::classic());
        char kind = 0, extra;
        if (!(rec >> kind)) return out;
        if (kind == '+') {
            Fish f{};
            if (pending || !(rec >> f.weight >> f.price) || (rec >> extra)
                || body != "+ " + rowText(f) || !validFish(f) || !addRow(f))
                return out;
        } else if (kind == 'S') {
            Cash before = 0, amount = 0;
            size_t count = 0;
            if (pending || !(rec >> before >> amount >> count) || (rec >> extra)
                || before < 0 || amount < 0 || count == 0 || count > out.stock.size())
                return out;
            Cash prefix = 0;
            for (size_t r = 0; r < count; ++r) prefix += out.stock[r].price;
            if (prefix != amount) return out;
            pending = true;
            pendingAmount = amount;
            pendingCount = count;
        } else if (kind == 'C') {
            Cash amount = 0;
            size_t count = 0;
            if (!pending || !(rec >> amount >> count) || (rec >> extra)
                || amount != pendingAmount || count != pendingCount) return out;
            out.stock.erase(out.stock.begin(),
                            out.stock.begin() + static_cast<std::ptrdiff_t>(count));
            out.sum -= amount;
            pending = false;
        } else return out;
        ++out.journalEntries;
    }
    if (!sawSnapshot && out.journalEntries == 0) return out;  // header only: truncated
    if (sawSnapshot) {
        const auto end = data.find("#end\n");
        const auto endCr = data.find("#end\r\n");
        out.journalBytes = end != std::string::npos ? data.size() - (end + 5)
            : endCr != std::string::npos ? data.size() - (endCr + 6) : 0;
    } else {
        out.journalBytes = data.size() - (data.find('\n') + 1);
    }
    if (pending) { out.error = OpenError::pendingSale; return out; }
    out.ok = true;
    out.error = OpenError::none;
    return out;
}

// H6: a missing final newline is tested on a copy through the full
// validator. Only a complete checksum-valid catch ('+') recovers; a
// torn sale record locks as pending, everything else is corruption.
// The original bytes are never modified by parsing.
inline Parsed parseInventory(const std::string& data) {
    if (!data.empty() && data.back() != '\n') {
        const auto nl = data.rfind('\n');
        const std::string last = nl == std::string::npos ? data : data.substr(nl + 1);
        Parsed out;
        if (last.rfind("S ", 0) == 0 || last.rfind("C ", 0) == 0
            || last == "S" || last == "C") {
            out.error = OpenError::pendingSale;
            return out;
        }
        if (last.rfind("+ ", 0) == 0) {
            Parsed candidate = parseInventoryStrict(data + "\n");
            if (candidate.ok) {
                candidate.recoveredTail = true;
                candidate.validBytes = data.size();
                // journalBytes already counts the appended newline:
                // the strict candidate was parsed from data + "\n".
                return candidate;
            }
        }
        return out;  // corrupt; preserved untouched by the caller
    }
    return parseInventoryStrict(data);
}

inline std::string snapshotText(const std::vector<Fish>& stock, Cash sum) {
    std::string rows;
    for (auto f : stock) { rows += rowText(f); rows += '\n'; }
    std::ostringstream out;
    out << "#fish-market v3\n#snapshot " << stock.size() << ' ' << sum << ' '
        << hex8(crc32(rows)) << '\n' << rows << "#end\n";
    return out.str();
}
inline std::string journalRecord(const std::string& body) {
    return body + ' ' + hex8(crc32(body)) + '\n';
}

class Inventory {
    fs::path file;
    HANDLE lockHandle = INVALID_HANDLE_VALUE;
    // Pinned inventory handle (H5): opened share-read only, so no other
    // writer can modify, delete or replace the file while we own it.
    // Every mutation first re-reads through this handle and compares
    // size + digest + file identity against the expected revision, so
    // even a same-size substitution that somehow bypassed sharing is
    // caught before any write or wallet credit.
    HANDLE dataHandle = INVALID_HANDLE_VALUE;
    DWORD volumeSerial = 0, fileIndexHigh = 0, fileIndexLow = 0;
    std::vector<Fish> stock;
    Cash sum = 0;
    bool locked = true;
    OpenError lastError = OpenError::ioError;
    std::string note;
    bool legacyIgnoredFlag = false;
    unsigned long long expectedSize = 0;
    uint64_t expectedDigest = 0;
    size_t journalEntries = 0;
    unsigned long long journalBytes = 0;
    bool compactionWanted = false;

    void releasePin() {
        if (dataHandle != INVALID_HANDLE_VALUE) {
            CloseHandle(dataHandle);
            dataHandle = INVALID_HANDLE_VALUE;
        }
    }
    void releaseLock() {
        releasePin();
        if (lockHandle != INVALID_HANDLE_VALUE) {
            CloseHandle(lockHandle);
            lockHandle = INVALID_HANDLE_VALUE;
        }
    }
    bool acquireLock() {
        // Exclusive ownership for the session: the lock file is held
        // open with no sharing, so a second plugin copy fails here
        // instead of double-selling the same stock. The file itself
        // may remain after exit; the held handle is the lock.
        const auto lockPath = fs::path(file.wstring() + L".lock");
        lockHandle = CreateFileW(lockPath.wstring().c_str(), GENERIC_WRITE, 0, nullptr,
                                 OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        return lockHandle != INVALID_HANDLE_VALUE;
    }
    bool pinFile() {
        releasePin();
        dataHandle = CreateFileW(file.wstring().c_str(),
                                 GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                                 nullptr);
        if (dataHandle == INVALID_HANDLE_VALUE) return false;
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(dataHandle, &info)) {
            releasePin();
            return false;
        }
        volumeSerial = info.dwVolumeSerialNumber;
        fileIndexHigh = info.nFileIndexHigh;
        fileIndexLow = info.nFileIndexLow;
        return true;
    }
    bool readPinned(std::string& contents) {
        if (dataHandle == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(dataHandle, &size) || size.QuadPart < 0
            || size.QuadPart > 16 * 1024 * 1024) return false;
        LARGE_INTEGER zero{};
        if (!SetFilePointerEx(dataHandle, zero, nullptr, FILE_BEGIN)) return false;
        contents.resize(static_cast<size_t>(size.QuadPart));
        size_t done = 0;
        while (done < contents.size()) {
            DWORD got = 0;
            if (!ReadFile(dataHandle, contents.data() + done,
                          static_cast<DWORD>(contents.size() - done), &got,
                          nullptr) || !got) return false;
            done += got;
        }
        return true;
    }
    // The file at our path must still be the pinned file, byte for
    // byte the revision we last validated or wrote (H5).
    bool verifyPinned() {
        if (dataHandle == INVALID_HANDLE_VALUE) return false;
        HANDLE pathHandle = CreateFileW(
            file.wstring().c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (pathHandle == INVALID_HANDLE_VALUE) return false;
        BY_HANDLE_FILE_INFORMATION info{};
        const bool identity = GetFileInformationByHandle(pathHandle, &info)
            && info.dwVolumeSerialNumber == volumeSerial
            && info.nFileIndexHigh == fileIndexHigh
            && info.nFileIndexLow == fileIndexLow;
        CloseHandle(pathHandle);
        if (!identity) return false;
        std::string data;
        return readPinned(data) && data.size() == expectedSize
            && digestBytes(data) == expectedDigest;
    }
    enum class Append { ok, failedClean, uncertain };
    // Append records durably through the pinned handle. On failure,
    // truncate back to the pre-append size (which was digest-validated
    // above): success means nothing was recorded (failedClean);
    // failure means the records may be on disk (uncertain) and the
    // caller must lock rather than guess.
    Append appendRecords(const std::string& data) {
        if (!verifyPinned()) return Append::uncertain;
#ifdef FM_TEST_FAULTS
        if (faults.failAppendBeforeWrite) {
            faults.failAppendBeforeWrite = false;
            return Append::failedClean;
        }
#endif
        LARGE_INTEGER end{};
        end.QuadPart = static_cast<LONGLONG>(expectedSize);
        bool ok = SetFilePointerEx(dataHandle, end, nullptr, FILE_BEGIN);
        DWORD written = 0;
        if (ok) ok = WriteFile(dataHandle, data.data(),
                               static_cast<DWORD>(data.size()), &written,
                               nullptr) && written == data.size();
        if (ok) ok = FlushFileBuffers(dataHandle);
#ifdef FM_TEST_FAULTS
        if (ok && faults.failAppendAfterWrite) {
            faults.failAppendAfterWrite = false;
            ok = false;
        }
        if (ok && faults.failCommitAppend && data.rfind("C ", 0) == 0) ok = false;
        if (ok && faults.failCommitOnce && data.rfind("C ", 0) == 0) {
            faults.failCommitOnce = false;
            ok = false;
        }
#endif
        if (ok) {
            expectedSize += data.size();
            expectedDigest = digestBytes(data, expectedDigest);
            journalBytes += data.size();
            return Append::ok;
        }
        // Roll back the partial/complete record.
#ifdef FM_TEST_FAULTS
        const bool skipRollback = faults.failRollback;
        faults.failRollback = false;
#else
        const bool skipRollback = false;
#endif
        bool rolledBack = false;
        if (!skipRollback) {
            LARGE_INTEGER start{};
            start.QuadPart = static_cast<LONGLONG>(expectedSize);
            rolledBack = SetFilePointerEx(dataHandle, start, nullptr, FILE_BEGIN)
                      && SetEndOfFile(dataHandle) && FlushFileBuffers(dataHandle);
        }
        return rolledBack ? Append::failedClean : Append::uncertain;
    }
    // Rewrite the snapshot (compaction / format migration). The exact
    // new bytes must verify through the re-pinned handle; there is no
    // count-plus-sum fallback (H5). A clean failure before the rename
    // leaves the old journal valid and compaction can retry later; a
    // mismatch after it locks.
    bool writeSnapshot() {
        if (!verifyPinned()) {
            locked = true;
            lastError = OpenError::conflict;
            return false;
        }
        const std::string text = snapshotText(stock, sum);
        const auto temp = writeTempFile(file, text);
        if (temp.empty()) return false;  // old file untouched, retry later
        // Unpin only for the rename; re-check the path still holds the
        // expected revision first so an intervening change aborts.
        releasePin();
        std::string current;
        if (!readBytes(file, current) || current.size() != expectedSize
            || digestBytes(current) != expectedDigest) {
            DeleteFileW(temp.wstring().c_str());
            locked = true;
            lastError = OpenError::conflict;
            return false;
        }
        if (!MoveFileExW(temp.wstring().c_str(), file.wstring().c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(temp.wstring().c_str());
            if (pinFile() && verifyPinned()) return false;  // clean defer
            locked = true;
            lastError = OpenError::conflict;
            return false;
        }
        std::string verify;
#ifdef FM_TEST_FAULTS
        const bool verifyOk = !faults.failVerify;
        faults.failVerify = false;
#else
        const bool verifyOk = true;
#endif
        if (!pinFile() || !verifyOk || !readPinned(verify) || verify != text) {
            locked = true;
            lastError = OpenError::conflict;
            return false;
        }
        expectedSize = text.size();
        expectedDigest = digestBytes(text);
        journalEntries = 0;
        journalBytes = 0;
        compactionWanted = false;
        return true;
    }
    void noteCompaction() {
        // Journal growth alone triggers compaction (M13): a large
        // snapshot by itself never re-triggers it.
        if (journalEntries >= 256 || journalBytes >= 256 * 1024)
            compactionWanted = true;
    }
    void resetState() {
        releaseLock();
        stock.clear();
        sum = 0;
        locked = true;
        note.clear();
        legacyIgnoredFlag = false;
        expectedSize = 0;
        expectedDigest = 0;
        journalEntries = 0;
        journalBytes = 0;
        compactionWanted = false;
    }
    bool failOpen(OpenError error) {
        lastError = error;
        stock.clear();
        sum = 0;
        locked = true;
        releaseLock();  // file preserved; repair + restart can retry
        return false;
    }
    // Open with the sidecar lock already held.
    bool openLocked() {
        const Presence here = presence(file);
        if (here == Presence::error) return failOpen(OpenError::ioError);
        if (here == Presence::absent) {
            // Brand new inventory: create the v3 file now so a later
            // zero-byte file unambiguously means truncation.
            const std::string text = snapshotText(stock, 0);
            if (!writeNewFile(file, text)) {
                // Appeared between check and create: fall through to parse.
                if (presence(file) != Presence::present)
                    return failOpen(OpenError::ioError);
            } else {
                if (!pinFile()) return failOpen(OpenError::ioError);
                expectedSize = text.size();
                expectedDigest = digestBytes(text);
                locked = false;
                lastError = OpenError::none;
                if (note.empty()) note = "new inventory created";
                return true;
            }
        }
        if (!pinFile()) {
            return failOpen(GetLastError() == ERROR_SHARING_VIOLATION
                                ? OpenError::lockedByOther
                                : OpenError::ioError);
        }
        std::string data;
        if (!readPinned(data)) return failOpen(OpenError::ioError);
        Parsed parsed = parseInventory(data);
        if (!parsed.ok) return failOpen(parsed.error);
        stock = std::move(parsed.stock);
        sum = parsed.sum;
        journalEntries = parsed.journalEntries;
        journalBytes = parsed.journalBytes;
        expectedSize = data.size();
        expectedDigest = digestBytes(data);
        if (parsed.recoveredTail) {
            // H6: byte-exact backup first, then append only the
            // missing newline. The validated catch is kept exactly
            // once; nothing is truncated.
            const auto backup = backupPath(file);
            if (backup.empty() || !writeNewFile(backup, data))
                return failOpen(OpenError::ioError);
            journalBytes -= 1;  // appendRecords re-adds the newline byte
            if (appendRecords("\n") != Append::ok)
                return failOpen(OpenError::ioError);
            note = "recovered a complete catch record missing its final "
                   "newline; original backed up beside it";
        }
        if (parsed.legacy) {
            const auto backup = backupPath(file);
            if (backup.empty() || !writeNewFile(backup, data))
                return failOpen(OpenError::ioError);
            if (!writeSnapshot())
                return failOpen(locked ? lastError : OpenError::ioError);
            note = "migrated legacy inventory format to v3; backup beside "
                   "it (rows already missing from the old file cannot be "
                   "inferred)";
        }
        locked = false;
        lastError = OpenError::none;
        noteCompaction();
        // Startup compaction is off the gameplay tick; do it now. A
        // locked result fails the open (M14); a clean failure defers
        // with the verified journal still usable.
        if (compactionWanted && !compact() && locked)
            return failOpen(lastError);
        return !locked;
    }
public:
#ifdef FM_TEST_FAULTS
    struct Faults {
        bool failAppendBeforeWrite = false;
        bool failAppendAfterWrite = false;
        bool failRollback = false;
        bool failCommitAppend = false;
        bool failCommitOnce = false;
        bool failVerify = false;
    } faults;
#endif
    Inventory() = default;
    Inventory(const Inventory&) = delete;
    Inventory& operator=(const Inventory&) = delete;
    ~Inventory() { releaseLock(); }

    bool open(const fs::path& path) {
        resetState();
        file = path;
        if (path.empty() || !acquireLock()) {
            lastError = GetLastError() == ERROR_SHARING_VIOLATION
                      ? OpenError::lockedByOther : OpenError::ioError;
            releaseLock();
            return false;
        }
        return openLocked();
    }
    // Startup path (N-F1, L3): take the inventory lock BEFORE any
    // migration decision, record the one-time legacy retirement in a
    // persisted marker under that lock, then open. A second copy
    // therefore cannot race the migration, and retired legacy stock
    // can never resurrect if the current file is later deleted.
    bool openFromDirectory(const fs::path& parent) {
        resetState();
        file = parent / L"fish-inventory.txt";
        if (parent.empty() || !acquireLock()) {
            lastError = GetLastError() == ERROR_SHARING_VIOLATION
                      ? OpenError::lockedByOther : OpenError::ioError;
            releaseLock();
            return false;
        }
        const auto legacy = parent / L"fish-cooler.txt";
        const auto marker = migrationMarkerPath(parent);
        const Presence current = presence(file);
        const Presence legacyHere = presence(legacy);
        const Presence markerHere = presence(marker);
        if (current == Presence::error || legacyHere == Presence::error
            || markerHere == Presence::error)
            return failOpen(OpenError::ioError);
        const bool retired = markerHere == Presence::present;
        if (retired && current == Presence::absent) {
            // A torn/invalid marker must not silently strand stock:
            // refuse rather than guess, files preserved.
            std::string markerText;
            if (!readBytes(marker, markerText)
                || markerText.rfind("retired", 0) != 0) {
                note = "migration marker unreadable; refusing to guess";
                return failOpen(OpenError::corrupt);
            }
        }
        const auto selection = selectInventory(parent, current, legacyHere,
                                               retired);
        legacyIgnoredFlag = selection.legacyIgnored;
        std::string preNote;
        if (selection.choice == InventoryChoice::migrateLegacy) {
            if (!migrateLegacyFile(selection.legacy, selection.path, preNote))
                return failOpen(OpenError::ioError);
        } else if (selection.legacyIgnored) {
            preNote = retired
                ? "legacy fish-cooler.txt is retired and ignored"
                : "both fish-inventory.txt and legacy fish-cooler.txt "
                  "exist; using fish-inventory.txt, legacy file left "
                  "untouched and retired";
        }
        if (!retired) {
            // Record the decision while still holding the lock. If
            // this write fails the legacy name is already gone (after
            // a rename) or still ignored while the current file
            // exists, and the next launch retries the marker.
            if (!writeNewFile(marker, "retired fish-cooler.txt\n")
                && presence(marker) != Presence::present)
                preNote += (preNote.empty() ? "" : "; ")
                         + std::string("could not persist migration marker");
        }
        const bool ok = openLocked();
        if (ok && !preNote.empty())
            note = preNote + (note.empty() ? "" : "; " + note);
        return ok;
    }
    bool ready() const { return !locked; }
    OpenError error() const { return lastError; }
    const std::string& openNote() const { return note; }
    bool legacyIgnored() const { return legacyIgnoredFlag; }
    const fs::path& path() const { return file; }
    Cash total() const { return sum; }
    size_t count() const { return stock.size(); }
    Cash firstPrice() const { return stock.empty() ? 0 : stock.front().price; }
    bool needsCompaction() const { return compactionWanted; }
    size_t journalEntryCount() const { return journalEntries; }
    unsigned long long journalByteCount() const { return journalBytes; }

    // Compact when the journal has grown; safe to call while suspended,
    // idle or at shutdown, never from catch processing (M13). A clean
    // failure leaves the journal valid and retries later.
    bool compact() {
        if (locked) return false;
        if (!compactionWanted) return true;
        return writeSnapshot();
    }

    KeepResult keepMany(const std::vector<Fish>& fish) {
        if (locked) return KeepResult::unavailable;
        if (fish.empty()) return KeepResult::added;
        if (stock.size() + fish.size() > maxStock) return KeepResult::unavailable;
        std::string records;
        Cash added = 0;
        for (auto f : fish) {
            if (!validFish(f)) return KeepResult::unavailable;
            records += journalRecord("+ " + rowText(f));
            added += f.price;
        }
        // Hard journal bound below the reader's 16 MiB limit (M13):
        // backpressure (the catch queue retries) instead of compacting
        // inside catch processing or growing without bound.
        if (journalEntries + fish.size() > 100'000
            || journalBytes + records.size() > 8ull * 1024 * 1024) {
            compactionWanted = true;
            return KeepResult::unavailable;
        }
        switch (appendRecords(records)) {
        case Append::ok:
            stock.insert(stock.end(), fish.begin(), fish.end());
            sum += added;
            journalEntries += fish.size();
            noteCompaction();  // deferred: menu/idle/startup/shutdown
            return KeepResult::added;
        case Append::failedClean:
            return KeepResult::failedClean;
        default:
            // Records may be on disk. Keep the rows in memory too and
            // lock; a restart reconciles from the file.
            stock.insert(stock.end(), fish.begin(), fish.end());
            sum += added;
            locked = true;
            lastError = OpenError::conflict;
            return KeepResult::uncertain;
        }
    }
    KeepResult keep(Fish fish) { return keepMany({fish}); }

    // Oldest-first prefix that fits the remaining wallet room. Zero-
    // price historical rows fit any room, including none, so a
    // zero-only prefix can be explicitly discarded (L4).
    Batch batchFor(Cash remaining) const {
        Batch batch;
        if (remaining < 0) return batch;
        for (auto f : stock) {
            if (f.price > remaining - batch.amount) break;
            batch.amount += f.price;
            ++batch.count;
        }
        return batch;
    }
    Batch batchAll() const { return {stock.size(), sum}; }

    // Sell exactly the quoted prefix batch. The pending record is
    // durable before the wallet is touched; the commit record after.
    // A crash between them leaves a pending sale that locks on open
    // for manual reconciliation — never an automatic replay. The
    // digest/identity check in appendRecords runs before the pending
    // record and therefore before any wallet credit (H5).
    template<class Wallet> Sale sellBatch(Batch batch, Wallet wallet) {
        if (locked || batch.count == 0 || batch.amount < 0
            || batch.count > stock.size()) return Sale::unavailable;
        Cash prefix = 0;
        for (size_t i = 0; i < batch.count; ++i) prefix += stock[i].price;
        if (prefix != batch.amount) return Sale::conflict;
        const auto before = wallet(0);
        if (!before || *before < 0) return Sale::unavailable;
        if (*before > walletLimit || batch.amount > walletLimit - *before)
            return Sale::full;
        const std::string pending = journalRecord(
            "S " + std::to_string(*before) + " " + std::to_string(batch.amount)
            + " " + std::to_string(batch.count));
        switch (appendRecords(pending)) {
        case Append::ok: break;
        case Append::failedClean: return Sale::diskError;
        default:
            locked = true;
            lastError = OpenError::conflict;
            return Sale::uncertain;  // pending record may exist; no credit yet
        }
        ++journalEntries;
        locked = true;  // until the commit record is durable
        const auto after = wallet(batch.amount);
        if (!after || *after != *before + batch.amount) return Sale::uncertain;
        // Payment is proven. Remove the rows in memory whatever happens
        // to the commit record; if it cannot be saved, stay locked and
        // say so distinctly instead of implying no sale.
        stock.erase(stock.begin(),
                    stock.begin() + static_cast<std::ptrdiff_t>(batch.count));
        sum -= batch.amount;
        const std::string commit = journalRecord(
            "C " + std::to_string(batch.amount) + " "
            + std::to_string(batch.count));
        // appendRecords verifies the digest, but locked only gates the
        // public entry points, so the commit can still append here.
        Append appended = appendRecords(commit);
        if (appended == Append::failedClean) appended = appendRecords(commit);
        if (appended != Append::ok) {
            lastError = OpenError::pendingSale;
            return Sale::paidUnrecorded;
        }
        ++journalEntries;
        locked = false;
        noteCompaction();
        return Sale::paid;
    }
    template<class Wallet> Sale sell(Wallet wallet) {
        return sellBatch(batchAll(), wallet);
    }
};
} // namespace fm
