// Deterministic symlink-swap (TOCTOU) probes for the
// fd-relative filesystem primitives behind `claw clean` and
// `claw init` (compiler/claw_driver/driver_fs.h).
//
// A real race cannot be scheduled deterministically from
// outside the process, so each probe performs the swap the
// race would perform, at exactly the point the old path-based
// code was vulnerable: after the preflight check, before the
// delete/write. The pinned parent fd plus O_NOFOLLOW/O_EXCL
// must keep the operation inside the real directory, and the
// outside target must stay byte-identical.
//
// POSIX only: on other platforms this prints a skip line and
// succeeds, matching the honest label that clean/init there
// keep the path-based implementation and are not live-proven.
#include "claw_driver/driver_fs.h"

#if defined(CLAW_DRIVER_FS_POSIX)

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace claw::driver::fs_detail;

namespace {

int failures = 0;

void expect(bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    }
}

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in),
                       std::istreambuf_iterator<char>());
}

void writeFile(const fs::path& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
}

Fd pinDir(const fs::path& path) {
    int err = 0;
    Fd fd = openDirPathComponents(fs::canonical(path), err);
    expect(static_cast<bool>(fd),
           "pin " + path.string() + ": " + std::strerror(err));
    return fd;
}

} // namespace

int main() {
    char tmpl[] = "/tmp/claw-driver-fs-tests.XXXXXX";
    const char* made = ::mkdtemp(tmpl);
    if (made == nullptr) {
        std::cerr << "mkdtemp failed\n";
        return 1;
    }
    const fs::path root = fs::canonical(made);
    const fs::path outside = root / "outside";
    fs::create_directories(outside / "nested");
    writeFile(outside / "keep.txt", "outside-keep\n");
    writeFile(outside / "nested" / "keep2.txt", "outside-keep2\n");

    // 1. removeTreeAt on a tree containing symlinks to outside:
    //    links are unlinked, targets untouched, count exact
    //    (tree + file + subdir + subfile + 2 links = 6).
    {
        const fs::path proj = root / "proj1";
        fs::create_directories(proj / "target" / "debug" / "sub");
        writeFile(proj / "target" / "debug" / "a", "a\n");
        writeFile(proj / "target" / "debug" / "sub" / "b", "b\n");
        fs::create_symlink(outside / "keep.txt",
                           proj / "target" / "debug" / "file-link");
        fs::create_directory_symlink(outside,
                                     proj / "target" / "debug" / "dir-link");
        Fd targetFd = pinDir(proj / "target");
        size_t removed = 0;
        int err = 0;
        expect(removeTreeAt(targetFd.get(), "debug", removed, err),
               std::string("removeTreeAt tree: ") + std::strerror(err));
        expect(removed == 6,
               "removeTreeAt count is exact, got " +
                   std::to_string(removed));
        expect(!fs::exists(proj / "target" / "debug"),
               "artifact tree is gone");
        expect(readFile(outside / "keep.txt") == "outside-keep\n",
               "symlinked outside file untouched");
        expect(readFile(outside / "nested" / "keep2.txt") ==
                   "outside-keep2\n",
               "symlinked outside tree untouched");
    }

    // 2. Intermediate swap after pinning (the clean race):
    //    preflight pins target/, then target/ is renamed away
    //    and a symlink to outside takes its path. Removal
    //    through the pinned fd deletes the real tree and
    //    cannot reach outside through the planted link.
    {
        const fs::path proj = root / "proj2";
        fs::create_directories(proj / "target" / "debug");
        writeFile(proj / "target" / "debug" / "a", "a\n");
        Fd targetFd = pinDir(proj / "target");
        fs::rename(proj / "target", proj / "target-real");
        fs::create_directory_symlink(outside, proj / "target");
        size_t removed = 0;
        int err = 0;
        expect(removeTreeAt(targetFd.get(), "debug", removed, err),
               std::string("removeTreeAt pinned intermediate: ") +
                   std::strerror(err));
        expect(removed == 2, "pinned removal count exact");
        expect(!fs::exists(proj / "target-real" / "debug"),
               "real artifact removed through pinned fd");
        expect(fs::is_symlink(proj / "target"),
               "planted symlink itself left in place");
        expect(readFile(outside / "keep.txt") == "outside-keep\n",
               "outside untouched by intermediate swap");
    }

    // 3. Artifact swapped for a symlink after preflight stat:
    //    only the link is unlinked.
    {
        const fs::path proj = root / "proj3";
        fs::create_directories(proj / "target" / "debug");
        writeFile(proj / "target" / "debug" / "a", "a\n");
        Fd targetFd = pinDir(proj / "target");
        struct stat st {};
        int err = 0;
        expect(statAtNoFollow(targetFd.get(), "debug", st, err) &&
                   S_ISDIR(st.st_mode),
               "preflight sees a real artifact directory");
        fs::remove_all(proj / "target" / "debug");
        fs::create_directory_symlink(outside, proj / "target" / "debug");
        size_t removed = 0;
        expect(removeTreeAt(targetFd.get(), "debug", removed, err),
               std::string("removeTreeAt swapped artifact: ") +
                   std::strerror(err));
        expect(removed == 1, "swapped artifact loses only the link");
        expect(readFile(outside / "keep.txt") == "outside-keep\n",
               "outside untouched by artifact swap");
    }

    // 4. openDirAt / component walk refuse symlinks outright.
    {
        const fs::path proj = root / "proj4";
        fs::create_directories(proj);
        fs::create_directory_symlink(outside, proj / "target");
        Fd projFd = pinDir(proj);
        int err = 0;
        Fd viaLink = openDirAt(projFd.get(), "target", err);
        expect(!viaLink && (err == ELOOP || err == ENOTDIR),
               "openDirAt refuses a symlink component");
        Fd walked = openDirPathComponents(proj / "target", err);
        expect(!walked && (err == ELOOP || err == ENOTDIR),
               "component walk refuses a symlink component");
        Fd relative = openDirPathComponents("relative/path", err);
        expect(!relative && err == EINVAL,
               "component walk refuses a relative path");
    }

    // 5. Exclusive creation never writes through a planted
    //    symlink or truncates an existing file (the init race).
    {
        const fs::path proj = root / "proj5";
        fs::create_directories(proj);
        fs::create_symlink(outside / "keep.txt", proj / "main.cat");
        writeFile(proj / "claw.toml", "already here\n");
        Fd projFd = pinDir(proj);
        int err = 0;
        Fd planted = createFileExclusiveAt(projFd.get(), "main.cat", err);
        expect(!planted && (err == EEXIST || err == ELOOP),
               "exclusive create refuses a planted symlink");
        expect(readFile(outside / "keep.txt") == "outside-keep\n",
               "planted symlink target not written through");
        Fd existing = createFileExclusiveAt(projFd.get(), "claw.toml", err);
        expect(!existing && err == EEXIST,
               "exclusive create refuses an existing file");
        expect(readFile(proj / "claw.toml") == "already here\n",
               "existing file not truncated");
        Fd fresh = createFileExclusiveAt(projFd.get(), "fresh.cat", err);
        expect(static_cast<bool>(fresh), "exclusive create makes a new file");
        expect(writeAll(fresh.get(), "fn main() {}\n", err),
               "writeAll writes the new file");
        fresh.reset();
        expect(readFile(proj / "fresh.cat") == "fn main() {}\n",
               "new file content exact");
    }

    // 6. Creation through a pinned directory after its path is
    //    swapped for a symlink (init into a renamed folder):
    //    the file lands in the real directory, not outside.
    {
        const fs::path proj = root / "proj6";
        fs::create_directories(proj);
        Fd projFd = pinDir(proj);
        fs::rename(proj, root / "proj6-real");
        fs::create_directory_symlink(outside, proj);
        int err = 0;
        Fd created = createFileExclusiveAt(projFd.get(), "main.cat", err);
        expect(static_cast<bool>(created),
               "create through pinned fd after path swap");
        expect(writeAll(created.get(), "real\n", err), "write pinned file");
        created.reset();
        expect(readFile(root / "proj6-real" / "main.cat") == "real\n",
               "file landed in the real directory");
        expect(!fs::exists(outside / "main.cat"),
               "nothing created outside through the planted link");
    }

    // 7. Missing entry is success with count 0; a plain file
    //    counts 1; mkdirAt + openDirAt chain creates folders.
    {
        const fs::path proj = root / "proj7";
        fs::create_directories(proj);
        writeFile(proj / "build", "not a folder\n");
        Fd projFd = pinDir(proj);
        size_t removed = 99;
        int err = 0;
        expect(removeTreeAt(projFd.get(), "absent", removed, err) &&
                   removed == 0,
               "missing entry removes nothing, successfully");
        // Clean preflighted an artifact folder: a regular file
        // swapped in at that name is refused, not deleted.
        expect(!removeTreeAt(projFd.get(), "build", removed, err,
                             /*requireDirectory=*/true) &&
                   err == ENOTDIR && removed == 0 &&
                   fs::exists(proj / "build"),
               "requireDirectory refuses a swapped-in regular file");
        expect(removeTreeAt(projFd.get(), "build", removed, err) &&
                   removed == 1,
               "plain file entry counts one");
        expect(mkdirAt(projFd.get(), "newproj", err), "mkdirAt creates");
        Fd child = openDirAt(projFd.get(), "newproj", err);
        expect(static_cast<bool>(child), "openDirAt opens the new folder");
        expect(!mkdirAt(projFd.get(), "newproj", err) && err == EEXIST,
               "mkdirAt reports EEXIST for a race-created folder");
    }

    // 8. publishStagingAt: validated old file is replaced;
    //    a destination swapped for a symlink (or a fake file)
    //    after preflight is refused with link, sentinel, and
    //    staging byte-identical; an absent destination is
    //    published NOREPLACE and a planted file there is
    //    judged, not clobbered.
    {
        const fs::path proj = root / "proj8";
        fs::create_directories(proj);
        writeFile(proj / "app", "prior-artifact\n");
        writeFile(proj / "sentinel.txt", "sentinel\n");
        Fd projFd = pinDir(proj);
        const auto onlyPriorArtifact = [](int dirFd, const char* name,
                                          FileIdentity& validated,
                                          int& err) -> int {
            Fd file = openFileAtNoFollow(dirFd, name, err);
            if (!file) {
                if (err == ELOOP || err == ENOENT) {
                    err = 0;
                    return 0;
                }
                return -1;
            }
            char buffer[64] = {};
            const ssize_t got = ::read(file.get(), buffer, sizeof(buffer) - 1);
            if (got < 0) {
                err = errno;
                return -1;
            }
            struct stat st {};
            if (::fstat(file.get(), &st) != 0) {
                err = errno;
                return -1;
            }
            validated = identityOfStat(st);
            err = 0;
            return std::string(buffer, static_cast<size_t>(got)) ==
                           "prior-artifact\n"
                       ? 1
                       : 0;
        };
        const auto stagingIdentityOf = [](const fs::path& path) {
            struct stat st {};
            FileIdentity identity;
            if (::stat(path.c_str(), &st) == 0) {
                identity = identityOfStat(st);
            }
            return identity;
        };
        int err = 0;
        bool refused = false;
        std::string stagingName;
        Fd staging = createStagingAt(projFd.get(), "app", stagingName, err);
        expect(static_cast<bool>(staging), "createStagingAt creates");
        expect(writeAll(staging.get(), "new-artifact\n", err),
               "write staging content");
        staging.reset();
        expect(publishStagingAt(projFd.get(), stagingName.c_str(), "app",
                                stagingIdentityOf(proj / stagingName),
                                onlyPriorArtifact, err, refused) &&
                   !refused,
               "publish over a validated prior artifact");
        expect(readFile(proj / "app") == "new-artifact\n",
               "published content exact");
        expect(!fs::exists(proj / stagingName),
               "staging name consumed by publish");

        // Swap destination for a symlink to the sentinel after
        // a fresh staging file exists (the .cat.o race).
        writeFile(proj / "app.cat.o", "prior-artifact\n");
        std::string staging2Name;
        Fd staging2 =
            createStagingAt(projFd.get(), "app.cat.o", staging2Name, err);
        expect(writeAll(staging2.get(), "new-object\n", err),
               "write second staging");
        staging2.reset();
        fs::remove(proj / "app.cat.o");
        fs::create_symlink(proj / "sentinel.txt", proj / "app.cat.o");
        expect(!publishStagingAt(
                   projFd.get(), staging2Name.c_str(), "app.cat.o",
                   stagingIdentityOf(proj / staging2Name),
                   onlyPriorArtifact, err, refused) &&
                   refused,
               "publish refuses a swapped-in symlink destination");
        expect(fs::is_symlink(proj / "app.cat.o") &&
                   readFile(proj / "sentinel.txt") == "sentinel\n",
               "swapped symlink and sentinel byte-identical");
        expect(readFile(proj / staging2Name) == "new-object\n",
               "staging intact after refusal");
        fs::remove(proj / staging2Name);
        fs::remove(proj / "app.cat.o");

        // Fake regular file swapped in: refused, intact.
        writeFile(proj / "fake.cat.o", "user data\n");
        std::string staging3Name;
        Fd staging3 =
            createStagingAt(projFd.get(), "fake.cat.o", staging3Name, err);
        expect(writeAll(staging3.get(), "new-object\n", err),
               "write third staging");
        staging3.reset();
        expect(!publishStagingAt(
                   projFd.get(), staging3Name.c_str(), "fake.cat.o",
                   stagingIdentityOf(proj / staging3Name),
                   onlyPriorArtifact, err, refused) &&
                   refused &&
                   readFile(proj / "fake.cat.o") == "user data\n",
               "publish refuses a fake prior artifact, sentinel intact");
        fs::remove(proj / staging3Name);

        // Absent destination publishes; staging names are unique.
        std::string staging4Name;
        std::string staging5Name;
        Fd staging4 =
            createStagingAt(projFd.get(), "fresh", staging4Name, err);
        Fd staging5 =
            createStagingAt(projFd.get(), "fresh", staging5Name, err);
        expect(staging4 && staging5 && staging4Name != staging5Name,
               "staging names unique and exclusive");
        expect(writeAll(staging4.get(), "fresh\n", err), "write fresh");
        staging4.reset();
        staging5.reset();
        fs::remove(proj / staging5Name);
        expect(publishStagingAt(
                   projFd.get(), staging4Name.c_str(), "fresh-out",
                   stagingIdentityOf(proj / staging4Name),
                   onlyPriorArtifact, err, refused),
               "publish to an absent destination");
        expect(readFile(proj / "fresh-out") == "fresh\n",
               "fresh publish content exact");

        // unlinkIfSameInodeAt: a swapped-in file is left alone.
        std::string staging6Name;
        Fd staging6 =
            createStagingAt(projFd.get(), "rollback", staging6Name, err);
        expect(writeAll(staging6.get(), "ours\n", err), "write rollback");
        fs::remove(proj / staging6Name);
        writeFile(proj / staging6Name, "swapped-in\n");
        expect(unlinkIfSameInodeAt(projFd.get(), staging6Name.c_str(),
                                   staging6.get(), err) &&
                   readFile(proj / staging6Name) == "swapped-in\n",
               "rollback unlink leaves a swapped-in file alone");
        staging6.reset();
        fs::remove(proj / staging6Name);
    }

    // 9. Identity-pinned publish (integration batch 32): the race
    //    swaps are performed inside the validator, at exactly
    //    the points a concurrent swap would land -- after
    //    validating the destination, after re-validating the
    //    exchanged old file, and onto the staging name
    //    itself. The any-regular-file validator mirrors the
    //    explicit-output/fmt contract (the approved file may
    //    be replaced whatever it contains); identity, not
    //    content, is what must refuse the swapped sentinel.
    {
        const fs::path proj = root / "proj9";
        fs::create_directories(proj);
        Fd projFd = pinDir(proj);
        int err = 0;
        bool refused = false;
        const auto anyRegular = [](int dirFd, const char* name,
                                   FileIdentity& validated,
                                   int& validateErr) -> int {
            struct stat st {};
            if (!statAtNoFollow(dirFd, name, st, validateErr)) {
                validateErr = 0;
                return 0;
            }
            validated = identityOfStat(st);
            validateErr = 0;
            return S_ISREG(st.st_mode) ? 1 : 0;
        };
        const auto makeStaging = [&](const std::string& stem,
                                     const std::string& content,
                                     std::string& name,
                                     FileIdentity& identity) {
            Fd staging = createStagingAt(projFd.get(), stem, name, err);
            expect(static_cast<bool>(staging), "proj9 staging created");
            expect(writeAll(staging.get(), content, err),
                   "proj9 staging written");
            expect(identityOfFd(staging.get(), identity, err),
                   "proj9 staging identity");
            staging.reset();
        };

        // 9a. Destination swapped for a sentinel after
        // validation, before the exchange: refused, sentinel
        // and approved file intact, nothing published.
        writeFile(proj / "app", "approved\n");
        writeFile(proj / "sentinel.txt", "sentinel\n");
        std::string stagingName;
        FileIdentity stagingIdentity;
        makeStaging("app", "new\n", stagingName, stagingIdentity);
        int calls = 0;
        const auto swapDestAfterValidate =
            [&](int dirFd, const char* name, FileIdentity& validated,
                int& validateErr) -> int {
            const int verdict =
                anyRegular(dirFd, name, validated, validateErr);
            if (++calls == 1 && verdict == 1) {
                fs::rename(proj / "app", proj / "app.orig");
                fs::rename(proj / "sentinel.txt", proj / "app");
            }
            return verdict;
        };
        expect(!publishStagingAt(projFd.get(), stagingName.c_str(),
                                 "app", stagingIdentity,
                                 swapDestAfterValidate, err, refused) &&
                   refused,
               "publish refuses destination swapped after validation");
        expect(readFile(proj / "app") == "sentinel\n" &&
                   readFile(proj / "app.orig") == "approved\n" &&
                   readFile(proj / stagingName) == "new\n",
               "sentinel, approved file, staging intact after 9a");
        fs::remove(proj / stagingName);
        fs::rename(proj / "app", proj / "sentinel.txt");
        fs::rename(proj / "app.orig", proj / "app");

        // 9b. Old file swapped for a sentinel after
        // re-validation, before the unlink: refused, sentinel
        // not deleted, new artifact not left published over
        // a moved sentinel.
        writeFile(proj / "app2", "approved2\n");
        writeFile(proj / "sentinel2.txt", "sentinel2\n");
        makeStaging("app2", "new2\n", stagingName, stagingIdentity);
        calls = 0;
        const auto swapStagingAfterRevalidate =
            [&](int dirFd, const char* name, FileIdentity& validated,
                int& validateErr) -> int {
            const int verdict =
                anyRegular(dirFd, name, validated, validateErr);
            if (++calls == 2 && verdict == 1) {
                fs::rename(proj / stagingName, proj / "old.orig");
                fs::rename(proj / "sentinel2.txt", proj / stagingName);
            }
            return verdict;
        };
        expect(!publishStagingAt(projFd.get(), stagingName.c_str(),
                                 "app2", stagingIdentity,
                                 swapStagingAfterRevalidate, err,
                                 refused) &&
                   refused,
               "publish refuses old file swapped before unlink");
        expect(readFile(proj / stagingName) == "sentinel2\n" &&
                   readFile(proj / "old.orig") == "approved2\n",
               "sentinel not deleted by publish unlink (9b)");
        fs::remove(proj / stagingName);
        fs::remove(proj / "old.orig");
        fs::remove(proj / "app2");

        // 9c. Swap-back must not move a sentinel swapped onto
        // the destination during re-validation: refused,
        // sentinel stays where the swap put it, old file
        // stays at the staging name, nothing deleted.
        writeFile(proj / "app3", "approved3\n");
        writeFile(proj / "sentinel3.txt", "sentinel3\n");
        makeStaging("app3", "new3\n", stagingName, stagingIdentity);
        calls = 0;
        const auto swapDestDuringRefusal =
            [&](int dirFd, const char* name, FileIdentity& validated,
                int& validateErr) -> int {
            const int verdict =
                anyRegular(dirFd, name, validated, validateErr);
            if (++calls == 2) {
                fs::rename(proj / "app3", proj / "new.orig");
                fs::rename(proj / "sentinel3.txt", proj / "app3");
                validateErr = 0;
                return 0;
            }
            return verdict;
        };
        expect(!publishStagingAt(projFd.get(), stagingName.c_str(),
                                 "app3", stagingIdentity,
                                 swapDestDuringRefusal, err, refused) &&
                   refused,
               "publish refuses with swapped destination (9c)");
        expect(readFile(proj / "app3") == "sentinel3\n" &&
                   readFile(proj / stagingName) == "approved3\n" &&
                   readFile(proj / "new.orig") == "new3\n",
               "swap-back moved nothing after identity mismatch (9c)");
        fs::remove(proj / stagingName);
        fs::remove(proj / "new.orig");
        fs::remove(proj / "app3");

        // 9d. Staging name swapped for a sentinel before
        // publish to an absent destination: refused, the
        // sentinel is not renamed over the destination.
        writeFile(proj / "sentinel4.txt", "sentinel4\n");
        makeStaging("app4", "new4\n", stagingName, stagingIdentity);
        fs::rename(proj / stagingName, proj / "staging.orig");
        fs::rename(proj / "sentinel4.txt", proj / stagingName);
        expect(!publishStagingAt(projFd.get(), stagingName.c_str(),
                                 "app4", stagingIdentity, anyRegular,
                                 err, refused) &&
                   refused && !fs::exists(proj / "app4") &&
                   readFile(proj / stagingName) == "sentinel4\n",
               "publish refuses swapped staging name (9d)");
        fs::remove(proj / stagingName);
        fs::remove(proj / "staging.orig");
    }

    // 10. removeTreeAt identity: a different entry swapped
    //     onto the preflighted name (clean's linkOnly and
    //     artifact-folder cases) is refused ESTALE and left
    //     intact; the judged entry removes exactly.
    {
        const fs::path proj = root / "proj10";
        fs::create_directories(proj / "target" / "debug");
        writeFile(proj / "target" / "debug" / "a", "a\n");
        writeFile(proj / "sentinel.txt", "sentinel\n");
        fs::create_symlink(proj / "sentinel.txt",
                           proj / "target" / "link");
        Fd targetFd = pinDir(proj / "target");
        int err = 0;
        FileIdentity linkIdentity;
        expect(identityAt(targetFd.get(), "link", linkIdentity, err) &&
                   linkIdentity.present,
               "preflight link identity captured");
        // Regular sentinel swapped onto the symlink name.
        fs::remove(proj / "target" / "link");
        fs::rename(proj / "sentinel.txt", proj / "target" / "link");
        size_t removed = 0;
        expect(!removeTreeAt(targetFd.get(), "link", removed, err,
                             false, 0, &linkIdentity) &&
                   err == ESTALE && removed == 0 &&
                   readFile(proj / "target" / "link") == "sentinel\n",
               "removeTreeAt refuses sentinel on preflighted link name");
        // Judged folder removes; a swapped folder refuses.
        FileIdentity debugIdentity;
        expect(identityAt(targetFd.get(), "debug", debugIdentity,
                          err),
               "preflight folder identity captured");
        fs::rename(proj / "target" / "debug", proj / "target" / "debug-real");
        fs::create_directories(proj / "target" / "debug");
        writeFile(proj / "target" / "debug" / "keep", "keep\n");
        expect(!removeTreeAt(targetFd.get(), "debug", removed, err,
                             true, 0, &debugIdentity) &&
                   err == ESTALE &&
                   readFile(proj / "target" / "debug" / "keep") ==
                       "keep\n",
               "removeTreeAt refuses swapped folder");
        fs::remove_all(proj / "target" / "debug");
        fs::rename(proj / "target" / "debug-real",
                   proj / "target" / "debug");
        expect(removeTreeAt(targetFd.get(), "debug", removed, err,
                            true, 0, &debugIdentity) &&
                   removed == 2,
               "removeTreeAt removes the judged folder exactly");
    }

    // 11. ensureDirAt: creates when absent, adopts a real
    //     folder, refuses a symlink/file swapped in.
    {
        const fs::path proj = root / "proj11";
        fs::create_directories(proj);
        Fd projFd = pinDir(proj);
        int err = 0;
        Fd made = ensureDirAt(projFd.get(), "build-info", err);
        expect(static_cast<bool>(made) &&
                   fs::is_directory(proj / "build-info"),
               "ensureDirAt creates a missing folder");
        Fd again = ensureDirAt(projFd.get(), "build-info", err);
        expect(static_cast<bool>(again),
               "ensureDirAt adopts the real folder");
        fs::create_directory_symlink(outside, proj / "deps");
        Fd viaLink = ensureDirAt(projFd.get(), "deps", err);
        expect(!viaLink && (err == ELOOP || err == ENOTDIR),
               "ensureDirAt refuses a symlink folder");
        writeFile(proj / "examples", "not a folder\n");
        Fd viaFile = ensureDirAt(projFd.get(), "examples", err);
        expect(!viaFile && err == ENOTDIR,
               "ensureDirAt refuses a regular file");
        expect(readFile(outside / "keep.txt") == "outside-keep\n",
               "outside untouched by ensureDirAt refusals");
    }

    std::error_code ec;
    fs::remove_all(root, ec);
    if (failures != 0) {
        std::cerr << "driver-fs tests: " << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "driver-fs tests: all symlink-swap probes passed\n";
    return 0;
}

#else

#include <iostream>

int main() {
    std::cout << "driver-fs tests: skipped (non-POSIX; clean/init keep "
                 "the path-based implementation there)\n";
    return 0;
}

#endif
