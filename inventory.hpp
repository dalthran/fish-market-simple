#pragma once
#include <windows.h>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <optional>
#include <sstream>
#include <vector>

namespace fm {
namespace fs = std::filesystem;
using Cash = long long;
struct Fish { float weight; Cash price; };
inline constexpr Cash walletLimit = 1'000'000;  // Retain the previous build's limit.

inline std::optional<Fish> quote(float lb) {
    if (!(lb > 0.01f && lb < 500.f)) return {};
    const int base = lb < 1 ? 8 : lb < 5 ? 18 : lb < 15 ? 35 : lb < 30 ? 55 : 80;
    return Fish{lb, std::llround(2. * base * std::pow(double(lb), 1.15))};
}

inline bool readBytes(const fs::path& file, std::string& contents) {
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    const auto n = input.tellg();
    if (n < 0 || n > 4*1024*1024) return false;
    contents.resize(static_cast<size_t>(n));
    input.seekg(0);
    return bool(input.read(contents.data(), n));
}

inline bool replaceFile(const fs::path& file, const std::string& data) {
    const auto temp = file.wstring() + L".tmp";
    HANDLE h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr)
              && written == data.size() && FlushFileBuffers(h);
    ok = CloseHandle(h) && ok;
    if (!ok || !MoveFileExW(temp.c_str(), file.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

enum class Sale { paid, unavailable, full, diskError, uncertain };
class Inventory {
    fs::path file;
    std::vector<Fish> stock;
    Cash sum = 0;
    bool locked = true;

    bool save(std::optional<Cash> before = {}) {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << "#fish-market v2\n";
        if (before) out << "#sale " << *before << " " << sum << "\n";
        out << std::fixed << std::setprecision(4);
        for (auto f : stock) out << f.weight << " " << f.price << "\n";
        if (!out || !replaceFile(file, out.str())) return false;
        std::string verify;
        if (!readBytes(file, verify) || verify != out.str()) {
            locked = true;  // The rename took effect, but its result is unknown.
            return false;
        }
        return true;
    }
public:
    bool open(const fs::path& path) {
        locked = true;
        file = path;
        stock.clear();
        sum = 0;
        std::error_code ec;
        if (!fs::exists(path, ec)) {
            locked = bool(ec);
            return !locked;
        }
        std::string data;
        if (!readBytes(path, data) || data.find('\0') != std::string::npos) return false;
        std::istringstream input(data);
        std::string line;
        while (std::getline(input, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line == "#fish-market v2") continue;
            // An outstanding #sale cannot be proven paid from a later wallet
            // balance. Leave the file intact for inspection, never debit cash.
            std::istringstream row(line);
            row.imbue(std::locale::classic());
            Fish f{};
            char extra;
            if (!(row >> f.weight >> f.price) || (row >> extra)
                || !(f.weight >= .01f && f.weight <= 500.f) || f.price < 0
                || f.price > 1'000'000 || stock.size() >= 100'000) return false;
            stock.push_back(f);
            sum += f.price;
        }
        locked = false;
        return true;
    }
    bool ready() const { return !locked; }
    Cash total() const { return sum; }
    size_t count() const { return stock.size(); }

    bool keep(Fish fish) {
        if (locked || stock.size() >= 100'000) return false;
        stock.push_back(fish);
        sum += fish.price;
        if (save()) return true;
        sum -= stock.back().price;
        stock.pop_back();
        return false;
    }

    template<class Wallet> Sale sell(Wallet wallet) {
        if (locked || sum <= 0) return Sale::unavailable;
        const auto before = wallet(0);
        if (!before || *before < 0) return Sale::unavailable;
        if (*before > walletLimit || sum > walletLimit - *before) return Sale::full;
        if (!save(*before)) return Sale::diskError;
        locked = true;
        const auto after = wallet(sum);
        if (!after || *after != *before + sum) return Sale::uncertain;
        stock.clear();
        sum = 0;
        if (!save()) return Sale::uncertain;
        locked = false;
        return Sale::paid;
    }
};
} // namespace fm
