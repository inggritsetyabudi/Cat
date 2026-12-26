#pragma once

// File-descriptor-relative filesystem primitives for the two
// commands that delete or create files by name: `claw clean`
// and `claw init`.
//
// The path-based forms (preflight with symlink_status, then
// remove_all / ofstream by path) have a time-of-check /
// time-of-use hole: a symlink swapped in between the check and
// the delete/write redirects the operation outside the project
// folder. These primitives close that hole on POSIX by pinning
// every directory that matters as an open file descriptor and
// resolving each remaining component with openat(O_NOFOLLOW):
//
//   * a pinned directory fd keeps naming the real directory
//     even if its path is renamed or replaced by a symlink
//     afterwards, so deletion/creation stays inside it;
//   * O_NOFOLLOW makes a component that was swapped for a
//     symlink fail (ELOOP, or ENOTDIR with O_DIRECTORY on
//     Linux) instead of being followed;
//   * O_CREAT|O_EXCL makes file creation fail rather than
//     truncate whatever appeared at the name after preflight;
//   * recursive removal stats every entry with
//     AT_SYMLINK_NOFOLLOW and unlinks symlinks themselves,
//     never their targets.
//
// What this does not claim: someone with write access inside
// the pinned tree can still replace an artifact directory with
// a different real directory (its contents are then removed --
// the removal is confined to the pinned namespace, which is
// the boundary clean/init can promise), and a bind mount inside
// the tree is crossed like any directory (mounting one needs
// privileges the project folder alone does not grant).
//
// Non-POSIX builds do not use this header: clean/init keep the
// path-based implementation there. Windows has no native
// backend and its CLI filesystem behavior is not live-proven;
// the fd hardening above is proven on GNU/Linux only.
#if defined(__unix__) || defined(__APPLE__)
#define CLAW_DRIVER_FS_POSIX 1

#include <cerrno>
#include <cstddef>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace claw::driver::fs_detail {

// RAII owner for one file descriptor.
class Fd {
public:
    Fd() = default;
    explicit Fd(int fd) : fd_(fd) {}
    ~Fd() { reset(); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&& other) noexcept : fd_(other.release()) {}
    Fd& operator=(Fd&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    int get() const { return fd_; }
    explicit operator bool() const { return fd_ >= 0; }
    int release() {
        const int fd = fd_;
        fd_ = -1;
        return fd;
    }
    void reset(int fd = -1) {
        if (fd_ >= 0) {
            ::close(fd_);
        }
        fd_ = fd;
    }

private:
    int fd_ = -1;
};

inline Fd dupFd(int fd, int& err) {
    const int copy = ::fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (copy < 0) {
        err = errno;
        return Fd{};
    }
    err = 0;
    return Fd(copy);
}

// Open one directory component relative to a pinned parent,
// refusing to follow a symlink at that component.
inline Fd openDirAt(int parentFd, const char* name, int& err) {
    const int fd = ::openat(parentFd, name,
                            O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        err = errno;
        return Fd{};
    }
    err = 0;
    return Fd(fd);
}

// Open an absolute, already-canonical directory path component
// by component, each step pinned and O_NOFOLLOW. A component
// swapped for a symlink after canonicalization fails
// (ELOOP/ENOTDIR)
// instead of redirecting the pin. The path must be absolute
// and free of ".." (canonical form); anything else is EINVAL.
inline Fd openDirPathComponents(const std::filesystem::path& absolute,
                                int& err) {
    if (!absolute.is_absolute()) {
        err = EINVAL;
        return Fd{};
    }
    int rootFd = ::open("/", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (rootFd < 0) {
        err = errno;
        return Fd{};
    }
    Fd current(rootFd);
    for (const auto& part : absolute) {
        const std::string component = part.string();
        if (component.empty() || component == "/" || component == ".") {
            continue;
        }
        if (component == "..") {
            err = EINVAL;
            return Fd{};
        }
        Fd next = openDirAt(current.get(), component.c_str(), err);
        if (!next) {
            return Fd{};
        }
        current = std::move(next);
    }
    err = 0;
    return current;
}

// Stat one entry relative to a pinned parent without following
// a symlink at the entry itself. A missing entry is reported
// as err == ENOENT, not as a hard failure of the caller.
inline bool statAtNoFollow(int parentFd, const char* name, struct stat& out,
                           int& err) {
    if (::fstatat(parentFd, name, &out, AT_SYMLINK_NOFOLLOW) != 0) {
        err = errno;
        return false;
    }
    err = 0;
    return true;
}

inline bool unlinkAt(int parentFd, const char* name, bool directory,
                     int& err) {
    if (::unlinkat(parentFd, name, directory ? AT_REMOVEDIR : 0) != 0) {
        err = errno;
        return false;
    }
    err = 0;
    return true;
}

inline bool mkdirAt(int parentFd, const char* name, int& err) {
    if (::mkdirat(parentFd, name, 0777) != 0) {
        err = errno;
        return false;
    }
    err = 0;
    return true;
}

// Create a new regular file relative to a pinned parent. Fails
// if anything -- regular file, symlink, directory -- already
// exists at the name, so a name planted after preflight is
// never truncated or written through.
inline Fd createFileExclusiveAt(int parentFd, const char* name, int& err) {
    const int fd = ::openat(parentFd, name,
                            O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW |
                                O_CLOEXEC,
                            0666);
    if (fd < 0) {
        err = errno;
        return Fd{};
    }
    err = 0;
    return Fd(fd);
}

inline bool writeAll(int fd, std::string_view data, int& err) {
    while (!data.empty()) {
        const ssize_t written = ::write(fd, data.data(), data.size());
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            err = errno;
            return false;
        }
        data.remove_prefix(static_cast<size_t>(written));
    }
    err = 0;
    return true;
}

// Recursively remove one entry (file, symlink, or directory
// tree) relative to a pinned parent, counting removed entries
// the way std::filesystem::remove_all counts them (the entry
// itself plus everything under it). Symlinks are unlinked,
// never followed, at every level; a directory swapped for a
// symlink between the stat and the open fails (ELOOP/
// ENOTDIR) and
// nothing outside the pinned parent is touched. An entry that
// vanishes concurrently is already in the desired state and
// counts as removed-by-someone-else (success, not counted).
// Depth is capped so a pathological tree cannot exhaust the
// stack; artifact trees are shallow by construction.
// With requireDirectory, the top entry must still be a
// directory (or a symlink, which loses only the link) when
// removal starts: clean preflighted an artifact folder, so a
// regular file swapped in afterwards is refused (ENOTDIR)
// instead of being deleted as if it were the artifact.
inline bool removeTreeAt(int parentFd, const char* name, size_t& removed,
                         int& err, bool requireDirectory = false,
                         int depth = 0) {
    removed = 0;
    if (depth > 512) {
        err = EINVAL;
        return false;
    }
    struct stat st {};
    if (!statAtNoFollow(parentFd, name, st, err)) {
        if (err == ENOENT) {
            err = 0;
            return true;
        }
        return false;
    }
    if (!S_ISDIR(st.st_mode)) {
        if (requireDirectory && !S_ISLNK(st.st_mode)) {
            err = ENOTDIR;
            return false;
        }
        // Regular file, symlink, or anything else: unlink the
        // entry itself. If it was swapped for a directory after
        // the stat, unlinkat without AT_REMOVEDIR fails (EISDIR)
        // instead of descending into the replacement.
        if (!unlinkAt(parentFd, name, false, err)) {
            if (err == ENOENT) {
                err = 0;
                return true;
            }
            return false;
        }
        removed = 1;
        return true;
    }
    Fd dir = openDirAt(parentFd, name, err);
    if (!dir) {
        if (err == ENOENT) {
            err = 0;
            return true;
        }
        return false;
    }
    std::vector<std::string> children;
    {
        Fd dup = dupFd(dir.get(), err);
        if (!dup) {
            return false;
        }
        DIR* stream = ::fdopendir(dup.release());
        if (stream == nullptr) {
            err = errno;
            return false;
        }
        errno = 0;
        while (const dirent* entry = ::readdir(stream)) {
            const std::string child = entry->d_name;
            if (child != "." && child != "..") {
                children.push_back(child);
            }
        }
        const int readErr = errno;
        ::closedir(stream);
        if (readErr != 0) {
            err = readErr;
            return false;
        }
    }
    for (const std::string& child : children) {
        size_t childRemoved = 0;
        if (!removeTreeAt(dir.get(), child.c_str(), childRemoved, err,
                          false, depth + 1)) {
            removed += childRemoved;
            return false;
        }
        removed += childRemoved;
    }
    if (!unlinkAt(parentFd, name, true, err)) {
        if (err == ENOENT) {
            err = 0;
            return true;
        }
        return false;
    }
    removed += 1;
    return true;
}

} // namespace claw::driver::fs_detail

#endif // POSIX
