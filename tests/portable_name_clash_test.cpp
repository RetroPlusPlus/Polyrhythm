// A portable directory whose name is already the application's own file, device-free. An executable named for the
// application sits in the directory the portable directory goes in, under the same name, so the directory is
// `<application>_data` there. Whether the two are one file is the file system's answer, so the volume's case rule
// decides, and a path where nothing stands yet is no clash. A different file in that place is refused as before.
//
// Each case but the last stands a temporary directory in for the application's directory and a file in it for the
// executable, through detail::userDataDirAt. The last resolves against the running test binary itself, through the
// public form, and removes what it made.
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include <gtest/gtest.h>

#include "retropp/app_identity.h"
#include "retropp/portable_install.h"
#include "retropp/save_store.h"
#include "src/save_store_testing.h"

namespace retropp {
namespace {

namespace fs = std::filesystem;

const AppIdentity kId{.organization = "RetroppTest", .application = "PortableApp"};
const PortableInstall kPortable{.enabled = true};

void removeQuietly(const fs::path& path) {
    std::error_code ec;
    fs::remove_all(path, ec);
}

class PortableNameClashTest : public ::testing::Test {
protected:
    void SetUp() override {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        app_ = fs::temp_directory_path() / (std::string("retropp-portable-name-clash-test-") + info->name());
        fs::remove_all(app_);
        fs::create_directories(app_);
    }
    void TearDown() override { removeQuietly(app_); }

    // A file standing in for an executable, beside which the portable directory is placed.
    fs::path standIn(const std::string& name) const {
        const fs::path file = app_ / name;
        std::ofstream{file} << "an executable";
        return file;
    }

    fs::path app_;
};

TEST_F(PortableNameClashTest, AnExecutableNamedForTheApplicationTakesTheDataSuffix) {
    const fs::path executable = standIn("PortableApp");

    const fs::path dir = detail::userDataDirAt(app_, kId, kPortable, executable);
    EXPECT_EQ(dir, app_ / "PortableApp_data");
    EXPECT_TRUE(fs::is_directory(dir)) << dir;
    // The executable is left as it is.
    EXPECT_TRUE(fs::is_regular_file(executable)) << executable;

    // The next run, with the directory already there, resolves to the same place.
    EXPECT_EQ(detail::userDataDirAt(app_, kId, kPortable, executable), dir);
}

TEST_F(PortableNameClashTest, AnotherFileInThatPlaceIsStillRefused) {
    const fs::path executable = standIn("SomeOtherProgram");
    std::ofstream{app_ / "PortableApp"} << "not the application";

    EXPECT_THROW((void)detail::userDataDirAt(app_, kId, kPortable, executable), SaveStoreError);
    EXPECT_FALSE(fs::exists(app_ / "PortableApp_data"));
}

TEST_F(PortableNameClashTest, AFirstRunIsNoClash) {
    // The executable is there; nothing stands where the directory goes.
    const fs::path executable = standIn("SomeOtherProgram");

    const fs::path dir = detail::userDataDirAt(app_, kId, kPortable, executable);
    EXPECT_EQ(dir, app_ / "PortableApp");
    EXPECT_TRUE(fs::is_directory(dir)) << dir;
}

TEST_F(PortableNameClashTest, TheVolumeDecidesTheCase) {
    // Whether the temporary directory's volume tells names apart by case.
    std::ofstream{app_ / "case-probe"} << "probe";
    const bool ignoresCase = fs::exists(app_ / "CASE-PROBE");
    fs::remove(app_ / "case-probe");

    // An executable spelled with other capitals than the application's name.
    const fs::path executable = standIn("portableapp");
    const fs::path dir = detail::userDataDirAt(app_, kId, kPortable, executable);
    if (ignoresCase) {
        // `PortableApp` names the executable on this volume, so the directory takes the suffix.
        EXPECT_EQ(dir, app_ / "PortableApp_data") << "a volume that ignores case";
    } else {
        // `PortableApp` and `portableapp` are two names here, and the first is free.
        EXPECT_EQ(dir, app_ / "PortableApp") << "a volume that tells case apart";
    }
    EXPECT_TRUE(fs::is_directory(dir)) << dir;
    EXPECT_TRUE(fs::is_regular_file(executable)) << executable;
}

TEST_F(PortableNameClashTest, TheRunningExecutableIsFound) {
    const fs::path executable = detail::executablePath();
    ASSERT_TRUE(fs::is_regular_file(executable)) << executable;

    // An application named for the test binary's own file, its directory beside the binary.
    const std::string name = executable.filename().string();
    const AppIdentity named{.organization = "RetroppTest", .application = name};
    const fs::path expected = executable.parent_path() / (name + "_data");

    // Through the seam with the executable left to its default: the running binary.
    const fs::path dir = detail::userDataDirAt(executable.parent_path(), named, kPortable);
    EXPECT_EQ(dir, expected);
    EXPECT_TRUE(fs::is_directory(dir)) << dir;

    // Through the public form, where the platform reports the application's directory.
    const fs::path resolved = userDataDir(named, kPortable);
    EXPECT_EQ(resolved.filename(), name + "_data");
    EXPECT_TRUE(fs::equivalent(resolved, dir)) << resolved;

    EXPECT_TRUE(fs::is_regular_file(executable)) << executable;
    removeQuietly(dir);
}

}  // namespace
}  // namespace retropp
