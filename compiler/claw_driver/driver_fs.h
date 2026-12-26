#pragma once

// File-descriptor-relative filesystem primitives for the
// commands that delete, create, or publish files by name:
// `claw clean`, `claw init`, `claw fmt`, and the artifact
// publish step of `claw build`.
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
//     never their targets;
//   * identity (device + inode) captured at preflight/read
//     time is re-verified at publish/removal time, so a
//     different regular file swapped onto a validated name
//     -- a user sentinel moved there, a copy of a prior
//     artifact, a planted file at a destination that was
//     absent -- is refused instead of overwritten or
//     deleted (integration batch 32: the content-only validators
//     accepted any regular file for explicit output/fmt,
//     and any marked copy for implicit paths).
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
#include <cstdint>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <functional>
#include <random>
#include <string>
#include <string_view>
#include <sys/stat.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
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

// Identity of one filesystem entry: the device + inode a
// name resolved to when it was judged. `present == false`
// records a judged-absent destination, so a file planted
// there afterwards is a different destination than the one
// that was approved, never a silent replacement target.
struct FileIdentity {
    bool present = false;
    dev_t device = 0;
    ino_t inode = 0;
    bool operator==(const FileIdentity& other) const {
        return present == other.present &&
               (!present ||
                (device == other.device && inode == other.inode));
    }
    bool operator!=(const FileIdentity& other) const {
        return !(*this == other);
    }
};

inline FileIdentity identityOfStat(const struct stat& st) {
    return FileIdentity{true, st.st_dev, st.st_ino};
}

inline bool identityOfFd(int fd, FileIdentity& out, int& err) {
    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        err = errno;
        return false;
    }
    out = identityOfStat(st);
    err = 0;
    return true;
}

// Identity of `name` inside a pinned parent, without
// following a symlink at the entry. Absence is a successful
// identity (present == false), not an error.
inline bool identityAt(int parentFd, const char* name,
                       FileIdentity& out, int& err) {
    struct stat st {};
    if (!statAtNoFollow(parentFd, name, st, err)) {
        if (err == ENOENT) {
            out = FileIdentity{};
            err = 0;
            return true;
        }
        return false;
    }
    out = identityOfStat(st);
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

// Open one folder component inside a pinned parent, creating
// it when absent, never following a symlink there: a
// component swapped for a symlink (or a regular file) after
// preflight fails in openDirAt instead of redirecting
// creation/writes outside the pinned tree. A real folder
// swapped in is adopted as the folder it is; its contents
// are still judged entry by entry by the caller.
inline Fd ensureDirAt(int parentFd, const char* name, int& err) {
    if (mkdirAt(parentFd, name, err)) {
        return openDirAt(parentFd, name, err);
    }
    if (err != EEXIST) {
        return Fd{};
    }
    return openDirAt(parentFd, name, err);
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
// Identity: when `expected` is given (clean's preflight
// identity for the top entry), a different entry swapped
// onto the name is refused (ESTALE) instead of removed --
// including a regular sentinel swapped onto a preflighted
// symlink name, which the link-only unlink used to delete.
// Children are captured with their identities when the
// parent is listed and re-verified in the recursion, so an
// entry swapped after listing is refused the same way. The
// remaining window is the adjacent stat/unlink pair itself:
// no syscall unlinks by inode, so a swap landing exactly
// between the final identity check and unlinkat is the
// documented residual, narrowed from the whole
// preflight-to-removal span to those two calls.
inline bool removeTreeAt(int parentFd, const char* name, size_t& removed,
                         int& err, bool requireDirectory = false,
                         int depth = 0,
                         const FileIdentity* expected = nullptr) {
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
    if (expected != nullptr &&
        identityOfStat(st) != *expected) {
        err = ESTALE;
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
    // The opened folder must be the entry that was stat'ed:
    // a folder swapped in between stat and open is not the
    // tree that was judged.
    {
        FileIdentity opened;
        if (!identityOfFd(dir.get(), opened, err)) {
            return false;
        }
        if (opened != identityOfStat(st)) {
            err = ESTALE;
            return false;
        }
    }
    std::vector<std::pair<std::string, FileIdentity>> children;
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
                children.emplace_back(child, FileIdentity{});
            }
        }
        const int readErr = errno;
        ::closedir(stream);
        if (readErr != 0) {
            err = readErr;
            return false;
        }
    }
    for (auto& [child, identity] : children) {
        if (!identityAt(dir.get(), child.c_str(), identity, err)) {
            return false;
        }
    }
    for (const auto& [child, identity] : children) {
        if (!identity.present) {
            continue; // vanished after listing: already gone
        }
        size_t childRemoved = 0;
        if (!removeTreeAt(dir.get(), child.c_str(), childRemoved, err,
                          false, depth + 1, &identity)) {
            removed += childRemoved;
            return false;
        }
        removed += childRemoved;
    }
    // Re-verify the folder itself before removing its name:
    // a different folder swapped onto the name while its
    // children were being removed is not ours to rmdir.
    {
        FileIdentity current;
        if (!identityAt(parentFd, name, current, err)) {
            return false;
        }
        if (!current.present) {
            err = 0;
            return true;
        }
        if (current != identityOfStat(st)) {
            err = ESTALE;
            return false;
        }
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

// Open one existing file relative to a pinned parent, refusing
// to follow a symlink at the entry itself.
inline Fd openFileAtNoFollow(int parentFd, const char* name, int& err) {
    const int fd = ::openat(parentFd, name,
                            O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        err = errno;
        return Fd{};
    }
    err = 0;
    return Fd(fd);
}

// Create a uniquely named staging file (O_CREAT|O_EXCL, mode
// 0600) relative to a pinned parent. The random name plus
// O_EXCL means staging can never name -- and therefore never
// truncate or write through -- a pre-existing user file or a
// planted symlink. On success `nameOut` holds the staging
// entry name inside the pinned directory and the returned fd
// owns the new empty file.
inline Fd createStagingAt(int parentFd, const std::string& prefix,
                          std::string& nameOut, int& err) {
    std::random_device random;
    const std::uint64_t seed =
        (static_cast<std::uint64_t>(random()) << 32) | random();
    const long pid = static_cast<long>(::getpid());
    for (int attempt = 0; attempt < 256; ++attempt) {
        const std::string name = prefix + "-" + std::to_string(pid) +
            "-" + std::to_string(seed) + "-" +
            std::to_string(attempt) + ".claw-staging";
        Fd fd = createFileExclusiveAt(parentFd, name.c_str(), err);
        if (fd) {
            // createFileExclusiveAt uses mode 0666&~umask; staging
            // content is not public until published, so tighten.
            if (::fchmod(fd.get(), 0600) != 0) {
                err = errno;
                int ignored = 0;
                unlinkAt(parentFd, name.c_str(), false, ignored);
                return Fd{};
            }
            nameOut = name;
            err = 0;
            return fd;
        }
        if (err != EEXIST) {
            return Fd{};
        }
    }
    err = EEXIST;
    return Fd{};
}

// Unlink `name` inside a pinned parent only when it still
// names the same inode as the open `fd`. Rollback paths use
// this so a file swapped in after creation is never deleted
// in place of the file this process created. Returns true
// when the entry is gone (unlinked by us, already absent, or
// a different inode we deliberately left alone).
inline bool unlinkIfSameInodeAt(int parentFd, const char* name, int fd,
                                int& err) {
    struct stat mine {};
    if (::fstat(fd, &mine) != 0) {
        err = errno;
        return false;
    }
    struct stat entry {};
    if (!statAtNoFollow(parentFd, name, entry, err)) {
        if (err == ENOENT) {
            err = 0;
            return true;
        }
        return false;
    }
    if (entry.st_dev != mine.st_dev || entry.st_ino != mine.st_ino) {
        err = 0;
        return true;
    }
    if (!unlinkAt(parentFd, name, false, err)) {
        if (err == ENOENT) {
            err = 0;
            return true;
        }
        return false;
    }
    err = 0;
    return true;
}

#if defined(__linux__)
// renameat2(2) wrapper: RENAME_NOREPLACE / RENAME_EXCHANGE are
// what make the publish step below atomic against a swapped
// destination. Returns false with errno in `err` on failure
// (including ENOSYS on a kernel/filesystem without support,
// where the caller falls back to validate-then-renameat).
inline bool renameAt2(int parentFd, const char* from, const char* to,
                      unsigned flags, int& err) {
#if defined(SYS_renameat2)
    const long rc = ::syscall(SYS_renameat2, parentFd, from, parentFd,
                              to, flags);
    if (rc != 0) {
        err = errno;
        return false;
    }
    err = 0;
    return true;
#else
    (void)parentFd;
    (void)from;
    (void)to;
    (void)flags;
    err = ENOSYS;
    return false;
#endif
}
#endif

// Validate the file currently at `name` inside the pinned
// parent before it may be replaced: 1 = replaceable,
// 0 = refused (the caller reports its own tutor), -1 = I/O
// error with `err` set. On 1 the callback also reports the
// identity it validated in `validated`, so publish can prove
// the entry exchanged away is exactly that file and not a
// different one swapped in during or after validation. The
// callback must open with O_NOFOLLOW (openFileAtNoFollow) so
// a symlink is judged as a symlink, never through its
// target, and must refuse an identity other than the one
// captured when the destination was approved (preflight for
// build outputs, read time for fmt, guard time for
// build-info): content shape alone accepts a swapped-in
// sentinel for explicit/fmt destinations and a marked copy
// for implicit ones (integration batch 32 probes).
using ValidateReplaceable = std::function<int(
    int parentFd, const char* name, FileIdentity& validated, int& err)>;

// Publish a staging file over its destination inside one
// pinned directory, without ever writing through a symlink
// swapped in after preflight and without clobbering a
// destination that stopped being replaceable. `stagingIdentity`
// is the identity of the staging file the caller created
// O_EXCL and wrote through its held fd; a staging name
// swapped for a different file is refused before anything
// moves, so a sentinel renamed onto the staging name is
// never published over the destination or deleted by
// cleanup:
//
//   * destination absent: renameat2(RENAME_NOREPLACE), so a
//     file planted at the name after preflight is not
//     overwritten -- the publish retries through the
//     validate-and-exchange path below instead, where the
//     validator's approved-absent identity refuses it;
//   * destination present: validate it (identity included),
//     re-verify both names still hold the staging and the
//     validated identities, then atomically exchange staging
//     and destination (renameat2(RENAME_EXCHANGE)) and
//     validate the old file again at the staging name,
//     identity included. If the swapped-in old file is not
//     replaceable (a symlink to a sentinel, a fake artifact,
//     a source inode, a different regular file than the one
//     approved), the exchange is swapped back -- but only
//     after re-verifying both names still hold exactly the
//     new and old identities, so the swap-back can never
//     move a sentinel swapped onto either name during
//     validation; when the identities no longer match,
//     nothing further is moved or deleted and the publish
//     fails honestly with every file intact wherever it is.
//     Only a validated old file, identity re-verified
//     immediately before, is unlinked.
//
// Rename itself never writes through a symlink (it replaces
// the link), so a sentinel target is safe at every instant;
// the exchange dance additionally preserves the link itself
// and any non-replaceable file swapped in mid-publish.
// On refusal `refused` is true and the staging file is left
// for the caller to remove (identity-checked, so a swapped
// staging name is left alone). On success the staging name
// is consumed. Non-Linux POSIX (and kernels/filesystems
// without renameat2) fall back to validate-then-renameat
// inside the pinned directory with the same identity
// re-verification immediately before the rename: still
// fd-pinned and symlink-safe for the target, with a narrow
// verify/rename window documented here rather than claimed
// closed. The same adjacent check/act window is the
// residual on Linux for the final unlink of the validated
// old file: no syscall unlinks by inode.
inline bool publishStagingAt(int parentFd, const char* staging,
                             const char* destination,
                             const FileIdentity& stagingIdentity,
                             const ValidateReplaceable& validateOld,
                             int& err, bool& refused) {
    refused = false;
    const auto nameIs = [&](const char* name,
                            const FileIdentity& identity) -> bool {
        FileIdentity current;
        int identityErr = 0;
        return identityAt(parentFd, name, current, identityErr) &&
               current == identity;
    };
    if (!nameIs(staging, stagingIdentity)) {
        // The staging name no longer names our staging file:
        // refuse without touching the destination or whatever
        // now sits at the staging name.
        refused = true;
        err = 0;
        return false;
    }
    struct stat st {};
    const bool present = statAtNoFollow(parentFd, destination, st, err);
    if (!present && err != ENOENT) {
        return false;
    }
#if defined(__linux__)
    constexpr unsigned kRenameNoReplace = 1u; // RENAME_NOREPLACE
    constexpr unsigned kRenameExchange = 2u;  // RENAME_EXCHANGE
    bool renameAt2Usable = true;
    if (!present) {
        if (renameAt2(parentFd, staging, destination,
                      kRenameNoReplace, err)) {
            return true;
        }
        if (err != EEXIST && err != ENOTEMPTY) {
            if (err != ENOSYS && err != EINVAL) {
                return false;
            }
            renameAt2Usable = false;
            // Portable publish to a still-absent destination:
            // identity-verified renameat inside the pinned
            // directory (the narrow verify/rename window
            // documented above).
            FileIdentity current;
            if (!identityAt(parentFd, destination, current, err)) {
                return false;
            }
            if (!current.present) {
                if (!nameIs(staging, stagingIdentity)) {
                    refused = true;
                    err = 0;
                    return false;
                }
                if (::renameat(parentFd, staging, parentFd,
                               destination) != 0) {
                    err = errno;
                    return false;
                }
                err = 0;
                return true;
            }
        }
        // A destination appeared after preflight: judge it
        // through the same validate-and-exchange path.
    }
    FileIdentity oldIdentity;
    const int verdict =
        validateOld(parentFd, destination, oldIdentity, err);
    if (verdict == 0) {
        refused = true;
        err = 0;
        return false;
    }
    if (verdict < 0) {
        return false;
    }
    // A swap during validation must not be exchanged away:
    // both names must still hold exactly the identities that
    // were judged.
    if (!nameIs(staging, stagingIdentity) ||
        !nameIs(destination, oldIdentity)) {
        refused = true;
        err = 0;
        return false;
    }
    if (!renameAt2Usable ||
        !renameAt2(parentFd, staging, destination, kRenameExchange,
                   err)) {
        if (renameAt2Usable && err != ENOSYS && err != EINVAL) {
            return false;
        }
        // Portable fallback: identity-verified renameat (above).
        if (::renameat(parentFd, staging, parentFd, destination) != 0) {
            err = errno;
            return false;
        }
        err = 0;
        return true;
    }
    FileIdentity revalidated;
    const int oldVerdict =
        validateOld(parentFd, staging, revalidated, err);
    const bool oldIntact = oldVerdict == 1 &&
                           revalidated == oldIdentity &&
                           nameIs(staging, oldIdentity) &&
                           nameIs(destination, stagingIdentity);
    if (!oldIntact) {
        const int validateErr = err;
        // Swap back only the exact pair that was exchanged.
        // If either name was swapped during re-validation,
        // moving anything could relocate a sentinel; leave
        // every file where it is and fail honestly.
        if (nameIs(staging, oldIdentity) &&
            nameIs(destination, stagingIdentity)) {
            int swapErr = 0;
            if (!renameAt2(parentFd, staging, destination,
                           kRenameExchange, swapErr)) {
                err = swapErr;
                return false;
            }
        }
        if (oldVerdict == 0 || oldVerdict == 1) {
            refused = true;
            err = 0;
        } else {
            err = validateErr;
        }
        return false;
    }
    // Unlink only the validated old file: open it O_NOFOLLOW
    // and let unlinkIfSameInodeAt re-verify its identity
    // immediately before the unlink.
    Fd oldFile = openFileAtNoFollow(parentFd, staging, err);
    if (!oldFile) {
        return false;
    }
    if (!unlinkIfSameInodeAt(parentFd, staging, oldFile.get(), err)) {
        return false;
    }
    err = 0;
    return true;
#else
    if (!present) {
        if (::renameat(parentFd, staging, parentFd, destination) != 0) {
            err = errno;
            return false;
        }
        err = 0;
        return true;
    }
    FileIdentity oldIdentity;
    const int verdict =
        validateOld(parentFd, destination, oldIdentity, err);
    if (verdict == 0) {
        refused = true;
        err = 0;
        return false;
    }
    if (verdict < 0) {
        return false;
    }
    if (!nameIs(staging, stagingIdentity) ||
        !nameIs(destination, oldIdentity)) {
        refused = true;
        err = 0;
        return false;
    }
    if (::renameat(parentFd, staging, parentFd, destination) != 0) {
        err = errno;
        return false;
    }
    err = 0;
    return true;
#endif
}

} // namespace claw::driver::fs_detail

#endif // POSIX
