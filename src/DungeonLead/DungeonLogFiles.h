/*
 * Dungeon Lead - a derivative module for mod-playerbots (AzerothCore), adding autonomous 5-man
 * dungeon leadership. https://github.com/Sugyn/mod-playerbots-dungeon-lead
 *
 * Copyright (C) 2026 the Dungeon Lead contributors. Licensed under the GNU General Public
 * License, version 2, or (at your option) any later version - see LICENSE in this repository.
 *
 * DungeonLogFiles.h
 *
 * The data files the module writes, with a limit. A file that would grow past its limit is renamed
 * to NAME.1 (an older NAME.1 to NAME.2 and so on) and a new one is started, always between two
 * whole lines. All files together stay under a hard total: the oldest renamed file goes first.
 * One thread uses an object of this class (the world thread); a rotation is a few renames and at
 * most a few deletions, whatever the size of the files.
 *
 * A rotation that fails (a locked file, a directory without write access) is reported once, the
 * lines go on into the current file, and it is tried again a minute later.
 * Dependency-free so tests/ can exercise it.
 */

#ifndef MOD_DUNGEONLEAD_LOGFILES_H
#define MOD_DUNGEONLEAD_LOGFILES_H

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace DungeonLeadKernel
{
    struct LogLimits
    {
        uint64_t maxFileBytes = 64ull << 20;  // one file
        uint32_t keepFiles = 5;               // renamed files kept per name, 0 = none
        uint64_t totalBytes = 512ull << 20;   // everything together

        bool operator==(LogLimits const& o) const
        {
            return maxFileBytes == o.maxFileBytes && keepFiles == o.keepFiles && totalBytes == o.totalBytes;
        }
    };

    class LogFiles
    {
    public:
        static constexpr uint32_t kMaxKeep = 99;
        static constexpr uint64_t kRetryMs = 60000;
        static constexpr std::chrono::minutes kLiveExtraAge{10};

        struct Spec
        {
            std::string name;
            std::string header;  // first line of every new file, newline included; may be empty
        };

        LogFiles(std::string dir, std::vector<Spec> specs) : _dir(std::move(dir)), _files(specs.size())
        {
            for (size_t i = 0; i < specs.size(); ++i)
                _files[i].spec = std::move(specs[i]);
        }
        ~LogFiles()
        {
            for (File& f : _files)
                Close(f);
        }
        LogFiles(LogFiles const&) = delete;
        LogFiles& operator=(LogFiles const&) = delete;

        // Other files of the module that count towards the total and may be deleted when it is
        // reached: names that start with `prefix` in `dir`. The newest of them may still be written
        // to: it stays while it is younger than kLiveExtraAge.
        void SetExtras(std::string dir, std::string prefix)
        {
            _extraDir = std::move(dir);
            _extraPrefix = std::move(prefix);
            _scanned = false;
        }

        void SetLimits(LogLimits limits)
        {
            limits.keepFiles = std::min(limits.keepFiles, kMaxKeep);
            if (limits == _limits)
                return;
            _limits = limits;
            _scanned = false;
        }

        // The size a file is renamed at: the live files alone never fill the total.
        uint64_t FileLimit() const
        {
            return std::max<uint64_t>(1, std::min(_limits.maxFileBytes, _limits.totalBytes / (_files.size() + 1)));
        }

        // Applies the limits to what is on disk now. Call it once before the server gets busy, so an
        // old file far over the limits is not dealt with in the middle of a game.
        void Enforce(uint64_t nowMs)
        {
            _nowMs = nowMs;
            Scan();
            for (File& f : _files)
                if (f.size > FileLimit())
                    Rotate(f, nowMs);
            FreeFor(0);
        }

        // Counts again what lies on disk (files another part of the module or the owner changed).
        void Refresh()
        {
            Scan();
            FreeFor(0);
        }

        // Before the lines of one flush: a file that could not be opened gets its next attempt, and an
        // extra file that is being written is measured again.
        void BeginBatch()
        {
            for (File& f : _files)
                f.openFailed = false;
            if (!_liveExtraPath.empty())
            {
                std::error_code ec;
                uint64_t const size = std::filesystem::file_size(_liveExtraPath, ec);
                _liveExtra = ec ? 0 : size;
            }
        }

        // Appends one whole line. False = the line is lost: the file cannot be written, or the total is
        // reached and nothing can be deleted or renamed.
        bool Write(size_t i, std::string const& line, uint64_t nowMs)
        {
            if (i >= _files.size())
                return false;
            _nowMs = nowMs;
            if (!_scanned)
                Enforce(nowMs);
            File& f = _files[i];
            if (f.size && f.size + line.size() > FileLimit())
                Rotate(f, nowMs);
            // the header counts always: making room can start this file anew
            if (!FreeFor(line.size() + f.spec.header.size()) || !Open(f))
                return false;
            if (std::fwrite(line.data(), 1, line.size(), f.handle) != line.size())
            {
                Close(f);
                return false;
            }
            f.size += line.size();
            return true;
        }

        // False = what was written since the last flush may not be on disk; the file is opened again
        // by the next line.
        bool Flush(size_t i)
        {
            if (i >= _files.size())
                return true;
            File& f = _files[i];
            if (std::exchange(f.lostOnClose, false))
                return false;
            if (!f.handle)
                return true;
            if (std::fflush(f.handle) == 0 && !std::ferror(f.handle))
                return true;
            Close(f);
            return false;
        }

        uint64_t Total() const
        {
            uint64_t n = _liveExtra + _stuck;
            for (File const& f : _files)
                n += f.size;
            for (Old const& o : _old)
                n += o.size;
            return n;
        }

        // Messages for the server log since the last call. A problem that stays is reported once.
        std::vector<std::string> TakeProblems() { return std::exchange(_problems, {}); }
        std::vector<std::string> TakeRemoved() { return std::exchange(_removed, {}); }

    private:
        struct File
        {
            Spec spec;
            FILE* handle = nullptr;
            uint64_t size = 0;
            bool openFailed = false;   // one attempt per flush
            bool lostOnClose = false;  // the last lines of the renamed file may be missing
            bool rotateFailing = false;
            uint64_t retryAtMs = 0;
        };
        struct Old
        {
            std::filesystem::path path;
            uint64_t size = 0;
            std::filesystem::file_time_type time{};
            uint32_t age = 0;  // the number behind the name; 0 = an extra file
        };

        std::filesystem::path Path(File const& f, uint32_t number = 0) const
        {
            return std::filesystem::path(_dir) / (number ? f.spec.name + "." + std::to_string(number) : f.spec.name);
        }

        static bool Close(File& f)
        {
            return !f.handle || std::fclose(std::exchange(f.handle, nullptr)) == 0;
        }

        // A file name for the server log: names are compared and shown without a conversion that can
        // throw (a name outside the code page of a Windows system).
        static std::string Shown(std::filesystem::path const& p)
        {
            std::filesystem::path const name = p.filename();
            std::string out;
            for (auto const c : name.native())
                out += c > 0 && c < 127 ? char(c) : '?';
            return out;
        }

        bool Open(File& f)
        {
            if (f.handle)
                return true;
            std::string const path = Path(f).string();
            if (!f.openFailed)
                f.handle = std::fopen(path.c_str(), "ab");
            f.openFailed = !f.handle;
            if (!f.handle)
                return false;
            std::fseek(f.handle, 0, SEEK_END);
            std::error_code ec;
            uint64_t const size = std::filesystem::file_size(path, ec);
            f.size = ec ? 0 : size;
            if (!f.size && !f.spec.header.empty() &&
                std::fwrite(f.spec.header.data(), 1, f.spec.header.size(), f.handle) == f.spec.header.size())
                f.size = f.spec.header.size();
            return true;
        }

        // The number of NAME.<number> (1..99, no leading zero), 0 = another file.
        using Native = std::filesystem::path::string_type;
        static uint32_t Number(Native const& file, Native const& name)
        {
            if (file.size() < name.size() + 2 || file.size() > name.size() + 3 || file.compare(0, name.size(), name) != 0 ||
                file[name.size()] != '.' || file[name.size() + 1] == '0')
                return 0;
            uint32_t n = 0;
            for (size_t i = name.size() + 1; i < file.size(); ++i)
            {
                if (file[i] < '0' || file[i] > '9')
                    return 0;
                n = n * 10 + uint32_t(file[i] - '0');
            }
            return n;
        }

        template <class Fn>
        static void EachFile(std::string const& dir, Fn&& fn)
        {
            std::error_code ec;
            std::filesystem::directory_iterator it(dir.empty() ? std::filesystem::path(".") : std::filesystem::path(dir), ec), end;
            for (; !ec && it != end; it.increment(ec))
            {
                std::error_code fe;
                if (!it->is_regular_file(fe) || fe)
                    continue;
                Old o;
                o.path = it->path();
                o.size = it->file_size(fe);
                if (fe)
                    continue;
                o.time = it->last_write_time(fe);
                fn(std::move(o));
            }
        }

        void Scan()
        {
            _scanned = true;
            _old.clear();
            _liveExtra = _stuck = 0;
            _liveExtraPath.clear();
            for (File& f : _files)
            {
                if (f.handle)
                    std::fflush(f.handle);
                std::error_code ec;
                uint64_t const size = std::filesystem::file_size(Path(f), ec);
                f.size = ec ? 0 : size;
                if (ec)
                    Close(f);  // deleted or moved away by the owner: the next line starts a new file
            }
            std::vector<Old> over;
            EachFile(_dir, [&](Old o) {
                Native const name = o.path.filename().native();
                for (File const& f : _files)
                    if (uint32_t const n = Number(name, std::filesystem::path(f.spec.name).native()))
                    {
                        o.age = n;
                        (n > _limits.keepFiles ? over : _old).push_back(std::move(o));
                        return;
                    }
            });
            for (Old const& o : over)
                Remove(o);
            if (!_extraPrefix.empty())
            {
                std::vector<Old> extras;
                Native const prefix = std::filesystem::path(_extraPrefix).native();
                EachFile(_extraDir, [&](Old o) {
                    if (o.path.filename().native().compare(0, prefix.size(), prefix) == 0)
                        extras.push_back(std::move(o));
                });
                auto const newest = std::max_element(extras.begin(), extras.end(),
                                                     [](Old const& a, Old const& b) { return a.time < b.time; });
                for (auto it = extras.begin(); it != extras.end(); ++it)
                    if (it != newest || std::filesystem::file_time_type::clock::now() - it->time > kLiveExtraAge)
                        _old.push_back(std::move(*it));
                    else
                    {
                        _liveExtra = it->size;
                        _liveExtraPath = it->path;
                    }
            }
        }

        bool Remove(Old const& o)
        {
            std::error_code ec;
            std::filesystem::remove(o.path, ec);
            if (ec)
            {
                if (_undeletable.insert(o.path.native()).second)
                    _problems.push_back("cannot delete " + Shown(o.path) + ": " + ec.message());
                return false;
            }
            _undeletable.erase(o.path.native());
            _removed.push_back(Shown(o.path) + " (" + std::to_string((o.size + (1u << 20) - 1) >> 20) + " MB)");
            return true;
        }

        // Deletes renamed files until `more` bytes fit under the total: first one that is over the
        // total by itself, then one over the limit of a file (it takes the place of many), then the oldest. With none left the largest live
        // file is renamed and goes too. False = there is no room, and nothing is deleted in vain.
        bool FreeFor(uint64_t more)
        {
            size_t renames = 0;
            while (Total() + more > _limits.totalBytes)
            {
                if (_liveExtra + _stuck + more > _limits.totalBytes)
                    return false;
                if (_old.empty())
                {
                    auto const largest = std::max_element(_files.begin(), _files.end(),
                                                          [](File const& a, File const& b) { return a.size < b.size; });
                    if (++renames > _files.size() || !largest->size || !Rotate(*largest, _nowMs))
                        return false;
                    continue;
                }
                uint64_t const limit = FileLimit();
                uint64_t const total = _limits.totalBytes;
                auto const oldest = std::min_element(_old.begin(), _old.end(), [limit, total](Old const& a, Old const& b) {
                    if ((a.size > total) != (b.size > total))
                        return a.size > total;
                    if ((a.size > limit) != (b.size > limit))
                        return a.size > limit;
                    return a.time != b.time ? a.time < b.time : a.age > b.age;
                });
                Old const o = *oldest;
                _old.erase(oldest);
                if (!Remove(o))
                    _stuck += o.size;  // still on disk; not tried again before the next scan
            }
            return true;
        }

        // The numbers move up only as far as the first free one, so a rename of the live file that
        // keeps failing costs the oldest file once and not one file per attempt.
        bool Rotate(File& f, uint64_t nowMs)
        {
            if (f.rotateFailing && nowMs < f.retryAtMs)
                return false;
            if (!Close(f))
                f.lostOnClose = true;
            std::error_code ec;
            if (!_limits.keepFiles)
                std::filesystem::remove(Path(f), ec);
            else
            {
                uint32_t free = 1;
                while (free < _limits.keepFiles && std::filesystem::exists(Path(f, free), ec))
                    ++free;
                std::filesystem::remove(Path(f, free), ec);  // there only when no number was free
                for (uint32_t n = free; !ec && n > 1; --n)
                    std::filesystem::rename(Path(f, n - 1), Path(f, n), ec);
                if (!ec)
                    std::filesystem::rename(Path(f), Path(f, 1), ec);
            }
            if (ec)
            {
                if (!f.rotateFailing)
                    _problems.push_back("cannot rotate " + f.spec.name + ": " + ec.message() + " - writing on into it");
                f.rotateFailing = true;
                f.retryAtMs = nowMs + kRetryMs;
            }
            else
                f.rotateFailing = false;
            Scan();
            return !f.rotateFailing;
        }

        std::string const _dir;
        std::string _extraDir;
        std::string _extraPrefix;
        LogLimits _limits;
        std::vector<File> _files;
        std::vector<Old> _old;
        std::vector<std::string> _problems;
        std::vector<std::string> _removed;
        uint64_t _liveExtra = 0;  // the extra file that may still be written to
        std::filesystem::path _liveExtraPath;
        uint64_t _stuck = 0;      // files that could not be deleted
        uint64_t _nowMs = 0;
        bool _scanned = false;
        std::set<std::filesystem::path::string_type> _undeletable;  // reported
    };
}

#endif
