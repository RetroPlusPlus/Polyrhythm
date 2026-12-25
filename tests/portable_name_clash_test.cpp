// The portable directory beside an executable named for the application, device-free. The portable directory is
// `<application>_data`, so an executable that carries the application's own name sits beside it and is left alone,
// and the per-user directory keeps the application's name as the platform makes it. Each case stands a temporary
// directory in for the application's directory through detail::userDataDirAt.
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

void removeQuietly(const fs::path& path) {
    std::error_code ec;
    fs::remove_all(path, ec);
}

// A directory path with any trailing separator dropped, so its last component is the directory's own name.
fs::path withoutTrailingSeparator(const fs::path& path) {
    return path.filename().empty() ? path.parent_path() : path;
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

    fs::path app_;
};

TEST_F(PortableNameClashTest, AFileNamedForTheApplicationIsLeftBesideIt) {
    // A file in the place and with the name an executable named for the application has.
    const fs::path executable = app_ / "PortableApp";
    std::ofstream{executable} << "an executable";

    const fs::path dir = detail::userDataDirAt(app_, kId, {.enabled = true});
    EXPECT_EQ(dir, app_ / "PortableApp_data");
    EXPECT_TRUE(fs::is_directory(dir)) << dir;
    EXPECT_TRUE(fs::is_regular_file(executable)) << executable;

    // The next run, with the directory already there, resolves to the same place.
    EXPECT_EQ(detail::userDataDirAt(app_, kId, {.enabled = true}), dir);
}

TEST_F(PortableNameClashTest, ThePerUserDirectoryKeepsTheApplicationsName) {
#if defined(__ANDROID__)
    GTEST_SKIP() << "On Android the per-user directory is the app's own storage, the same for every identity.";
#endif
    // An identity of its own, so removing what it made touches no other case's directory.
    const AppIdentity id{.organization = "RetroppTest", .application = "PortableNameClashPerUser"};
    const fs::path perUser = withoutTrailingSeparator(detail::userDataDirAt(app_, id, {.allowFile = false}));
    EXPECT_EQ(perUser.filename(), "PortableNameClashPerUser") << perUser;
    EXPECT_EQ(perUser.parent_path().filename(), "RetroppTest") << perUser;
    removeQuietly(perUser);
}

}  // namespace
}  // namespace retropp
