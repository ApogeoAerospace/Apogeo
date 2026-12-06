#include <gtest/gtest.h>

#include "SimulationEngine.h"
#include "ConfigManager.h"
#include "state_vector_generated.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

/**
 * @file test_zero_force_integration.cpp
 * @brief Full-cycle tests for motion with zero resultant force and torque.
 *
 * Analytical checks and tolerances
 * --------------------------------
 * With F = 0 and torque = 0 the translational solution is uniform motion:
 *   x(t) = x0 + v0 * t,   v(t) = v0.
 * 100 steps of dt = 0.01 s are t = 1 s. From the origin with v = (10, 0, 0) m/s
 * the position is (10, 0, 0) m and the velocity is unchanged.
 * Euler, RK4, and velocity-Verlet are exact for zero acceleration in real
 * arithmetic. The absolute tolerance of 1e-4 per component covers the
 * double-to-float round trip of the FlatBuffer state.
 *
 * With spherical inertia and zero torque, omega stays constant because
 * omega x (I omega) = 0. After 1 s at 1 rad/s about Z the rotation angle is
 * 1 rad. The expected quaternion, schema order (x, y, z, w), is
 *   (0, 0, sin(0.5), cos(0.5)).
 * The reported angular error is the angle between that quaternion and the
 * integrated one. Euler's local error over dt = 0.01 s accumulates to about
 * 1e-5 rad in one second, inside the 1e-4 rad limit. RK4, which Verlet uses
 * for rotation, is tighter. The quaternion is renormalized every step, so its
 * norm stays within 1e-5 of 1.
 *
 * dt = 0.01 s is not exact in binary. Summing it 100 times in float and in
 * double still lands within 1e-5 s of 1 s.
 *
 * CoastWithoutForcePlugins is the regression for the original defect: the
 * cycle used to advance sim_time and skip the integrator, leaving the position
 * at the origin. It fails on that code and passes once coasting is integrated.
 */

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

constexpr int kTicks = 100;
constexpr double kStep = 0.01;
constexpr double kDuration = 1.0;
constexpr double kComponentTolerance = 1e-4;
constexpr double kTimeTolerance = 1e-5;
constexpr double kAngleTolerance = 1e-4;
constexpr double kNormTolerance = 1e-5;

std::string plugin_library_path() {
    const fs::path candidates[] = {
        "constant_force_plugin.dll",
        "bin/constant_force_plugin.dll",
        "constant_force_plugin.so",
        "bin/constant_force_plugin.so",
        "libconstant_force_plugin.so",
        "constant_force_plugin.dylib",
        "bin/constant_force_plugin.dylib",
        "libconstant_force_plugin.dylib",
    };
    for (const auto& candidate : candidates) {
        if (fs::exists(candidate)) {
            return candidate.generic_string();
        }
    }
    return {};
}

json base_state(double vx, double vy, double vz, double wx, double wy, double wz) {
    return json{
        {"sim_time", 0.0},
        {"dt", kStep},
        {"position", {{"x", 0.0}, {"y", 0.0}, {"z", 0.0}}},
        {"velocity", {{"x", vx}, {"y", vy}, {"z", vz}}},
        {"orientation", {{"x", 0.0}, {"y", 0.0}, {"z", 0.0}, {"w", 1.0}}},
        {"angular_velocity", {{"x", wx}, {"y", wy}, {"z", wz}}},
        {"total_mass", 1000.0},
        {"cg_location", {{"x", 1.0}, {"y", 2.0}, {"z", 3.0}}},
        {"inertia_tensor", {
            {"ixx", 8.0}, {"iyy", 8.0}, {"izz", 8.0},
            {"ixy", 0.0}, {"ixz", 0.0}, {"iyz", 0.0}
        }},
        {"propellant_masses", json::array({200.0, 150.0})},
        {"mach_number", 0.5},
        {"dynamic_pressure", 1500.0},
        {"angle_of_attack", 2.0},
        {"sideslip_angle", -1.0},
        {"atm_density", 1.25},
        {"atm_pressure", 101325.0},
        {"atm_temperature", 288.0},
        {"wind_velocity", {{"x", 3.0}, {"y", -2.0}, {"z", 1.0}}},
        {"gravity", {{"x", 0.0}, {"y", -9.81}, {"z", 0.0}}},
        {"engines", json::array({
            {{"throttle", 0.5}, {"tvc_angles", {{"x", 0.25}, {"y", -0.5}, {"z", 0.125}}}}
        })},
        {"surface_deflections", json::array({0.5, -0.25, 0.125})}
    };
}

json force_plugin(const std::string& name, const std::string& library, double fx) {
    return json{
        {"name", name},
        {"type", 1},
        {"library_path", library},
        {"enabled", true},
        {"parameters", {
            {"force", {{"x", fx}, {"y", 0.0}, {"z", 0.0}}},
            {"torque", {{"x", 0.0}, {"y", 0.0}, {"z", 0.0}}}
        }}
    };
}

void write_json(const fs::path& path, const json& document) {
    std::ofstream file(path);
    file << document.dump(4);
}

double quaternion_angle_error(double x, double y, double z, double w,
                              double ex, double ey, double ez, double ew) {
    const double norm = std::sqrt(x * x + y * y + z * z + w * w);
    const double expected_norm = std::sqrt(ex * ex + ey * ey + ez * ez + ew * ew);
    if (norm > 0.0) {
        x /= norm;
        y /= norm;
        z /= norm;
        w /= norm;
    }
    if (expected_norm > 0.0) {
        ex /= expected_norm;
        ey /= expected_norm;
        ez /= expected_norm;
        ew /= expected_norm;
    }
    double dot = std::abs(x * ex + y * ey + z * ez + w * ew);
    if (dot > 1.0) {
        dot = 1.0;
    }
    return 2.0 * std::acos(dot);
}

void expect_component(const char* label, double obtained, double expected) {
    EXPECT_NEAR(obtained, expected, kComponentTolerance) << label;
}

void expect_preserved(const state_vector::GeneralState* state) {
    ASSERT_NE(state, nullptr);
    EXPECT_FLOAT_EQ(state->dt(), static_cast<float>(kStep));
    EXPECT_FLOAT_EQ(state->total_mass(), 1000.0f);
    ASSERT_NE(state->cg_location(), nullptr);
    EXPECT_FLOAT_EQ(state->cg_location()->x(), 1.0f);
    EXPECT_FLOAT_EQ(state->cg_location()->y(), 2.0f);
    EXPECT_FLOAT_EQ(state->cg_location()->z(), 3.0f);

    ASSERT_NE(state->inertia_tensor(), nullptr);
    EXPECT_FLOAT_EQ(state->inertia_tensor()->ixx(), 8.0f);
    EXPECT_FLOAT_EQ(state->inertia_tensor()->iyy(), 8.0f);
    EXPECT_FLOAT_EQ(state->inertia_tensor()->izz(), 8.0f);
    EXPECT_FLOAT_EQ(state->inertia_tensor()->ixy(), 0.0f);
    EXPECT_FLOAT_EQ(state->inertia_tensor()->ixz(), 0.0f);
    EXPECT_FLOAT_EQ(state->inertia_tensor()->iyz(), 0.0f);

    ASSERT_NE(state->propellant_masses(), nullptr);
    ASSERT_EQ(state->propellant_masses()->size(), 2u);
    EXPECT_FLOAT_EQ(state->propellant_masses()->Get(0), 200.0f);
    EXPECT_FLOAT_EQ(state->propellant_masses()->Get(1), 150.0f);

    EXPECT_FLOAT_EQ(state->mach_number(), 0.5f);
    EXPECT_FLOAT_EQ(state->dynamic_pressure(), 1500.0f);
    EXPECT_FLOAT_EQ(state->angle_of_attack(), 2.0f);
    EXPECT_FLOAT_EQ(state->sideslip_angle(), -1.0f);
    EXPECT_FLOAT_EQ(state->atm_density(), 1.25f);
    EXPECT_FLOAT_EQ(state->atm_pressure(), 101325.0f);
    EXPECT_FLOAT_EQ(state->atm_temperature(), 288.0f);

    ASSERT_NE(state->wind_velocity(), nullptr);
    EXPECT_FLOAT_EQ(state->wind_velocity()->x(), 3.0f);
    EXPECT_FLOAT_EQ(state->wind_velocity()->y(), -2.0f);
    EXPECT_FLOAT_EQ(state->wind_velocity()->z(), 1.0f);
    ASSERT_NE(state->gravity(), nullptr);
    EXPECT_FLOAT_EQ(state->gravity()->x(), 0.0f);
    EXPECT_FLOAT_EQ(state->gravity()->y(), static_cast<float>(-9.81));
    EXPECT_FLOAT_EQ(state->gravity()->z(), 0.0f);

    ASSERT_NE(state->engines(), nullptr);
    ASSERT_EQ(state->engines()->size(), 1u);
    const auto* engine = state->engines()->Get(0);
    ASSERT_NE(engine, nullptr);
    EXPECT_FLOAT_EQ(engine->throttle(), 0.5f);
    EXPECT_FLOAT_EQ(engine->tvc_angles().x(), 0.25f);
    EXPECT_FLOAT_EQ(engine->tvc_angles().y(), -0.5f);
    EXPECT_FLOAT_EQ(engine->tvc_angles().z(), 0.125f);

    ASSERT_NE(state->surface_deflections(), nullptr);
    ASSERT_EQ(state->surface_deflections()->size(), 3u);
    EXPECT_FLOAT_EQ(state->surface_deflections()->Get(0), 0.5f);
    EXPECT_FLOAT_EQ(state->surface_deflections()->Get(1), -0.25f);
    EXPECT_FLOAT_EQ(state->surface_deflections()->Get(2), 0.125f);
}

} // namespace

class ZeroForceIntegrationTest : public ::testing::TestWithParam<const char*> {
protected:
    void SetUp() override {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        std::string name = info == nullptr ? "case" : info->name();
        for (char& ch : name) {
            if (ch == '/' || ch == '\\') {
                ch = '_';
            }
        }
        work_dir_ = fs::path("zero_force_cycle") / (std::string(GetParam()) + "_" + name);
        fs::create_directories(work_dir_);
    }

    void TearDown() override {
        std::error_code error;
        fs::remove_all(work_dir_, error);
    }

    const state_vector::GeneralState* run(double vx, double vy, double vz,
                                           double wx, double wy, double wz,
                                           bool opposite_forces) {
        const std::string method = GetParam();
        const fs::path state_path = work_dir_ / "state.json";
        const fs::path config_path = work_dir_ / "config.json";
        write_json(state_path, base_state(vx, vy, vz, wx, wy, wz));

        json plugins = json::array();
        if (opposite_forces) {
            const std::string library = plugin_library_path();
            if (library.empty()) {
                ADD_FAILURE() << "constant_force_plugin was not built next to the tests";
                return nullptr;
            }
            plugins.push_back(force_plugin("force_pos", library, 250.0));
            plugins.push_back(force_plugin("force_neg", library, -250.0));
        }

        json config = {
            {"simulation", {
                {"duration", 10.0},
                {"max_iterations", 1000},
                {"enable_logging", true},
                {"log_file", (work_dir_ / "test.log").generic_string()},
                {"log_level", "ERROR"}
            }},
            {"plugins", plugins},
            {"initial_state_file", state_path.generic_string()},
            {"output_directory", (work_dir_ / "output").generic_string()},
            {"mission_environment", {
                {"integrator_config", {{"method", method}}}
            }}
        };
        write_json(config_path, config);

        auto& config_manager = Apogeo::ConfigManager::getInstance();
        if (!config_manager.loadConfig(config_path.generic_string())) {
            ADD_FAILURE() << "failed to load " << config_path;
            return nullptr;
        }
        if (!engine_.initialize_from_loaded_config()) {
            ADD_FAILURE() << "engine initialization failed";
            return nullptr;
        }

        EXPECT_EQ(engine_.get_integrator_type_name(), method);
        for (int tick = 0; tick < kTicks; ++tick) {
            engine_.run_tick();
        }

        state_buffer_ = engine_.copy_state_buffer();
        return state_vector::GetGeneralState(state_buffer_.data());
    }

    fs::path work_dir_;
    Apogeo::SimulationEngine engine_;
    std::vector<uint8_t> state_buffer_;
};

TEST_P(ZeroForceIntegrationTest, CoastWithoutForcePlugins) {
    const auto* state = run(10.0, 0.0, 0.0, 0.0, 0.0, 0.0, false);
    ASSERT_NE(state, nullptr);
    ASSERT_NE(state->position(), nullptr);
    ASSERT_NE(state->velocity(), nullptr);

    std::cout << std::setprecision(9);
    std::cout << "RESULT translation " << GetParam()
              << " expected_pos=(10, 0, 0) obtained_pos=("
              << state->position()->x() << ", " << state->position()->y() << ", " << state->position()->z()
              << ") expected_vel=(10, 0, 0) obtained_vel=("
              << state->velocity()->x() << ", " << state->velocity()->y() << ", " << state->velocity()->z()
              << ") engine_time=" << engine_.get_simulation_time()
              << " state_time=" << state->sim_time()
              << " ticks=" << engine_.get_iteration_count()
              << std::endl;

    expect_component("position.x", state->position()->x(), 10.0);
    expect_component("position.y", state->position()->y(), 0.0);
    expect_component("position.z", state->position()->z(), 0.0);
    expect_component("velocity.x", state->velocity()->x(), 10.0);
    expect_component("velocity.y", state->velocity()->y(), 0.0);
    expect_component("velocity.z", state->velocity()->z(), 0.0);
    EXPECT_EQ(engine_.plugin_count(), 0u);
    EXPECT_EQ(engine_.get_iteration_count(), static_cast<uint64_t>(kTicks));
    EXPECT_NEAR(engine_.get_simulation_time(), kDuration, kTimeTolerance);
    EXPECT_NEAR(state->sim_time(), kDuration, kTimeTolerance);
    expect_preserved(state);
}

TEST_P(ZeroForceIntegrationTest, SpinAboutZWithoutTorque) {
    const auto* state = run(0.0, 0.0, 0.0, 0.0, 0.0, 1.0, false);
    ASSERT_NE(state, nullptr);
    ASSERT_NE(state->orientation(), nullptr);
    ASSERT_NE(state->angular_velocity(), nullptr);

    const double half = 0.5;
    const double expected_z = std::sin(half);
    const double expected_w = std::cos(half);
    const double x = state->orientation()->x();
    const double y = state->orientation()->y();
    const double z = state->orientation()->z();
    const double w = state->orientation()->w();
    const double angle_error = quaternion_angle_error(x, y, z, w, 0.0, 0.0, expected_z, expected_w);
    const double norm = std::sqrt(x * x + y * y + z * z + w * w);

    std::cout << std::setprecision(9);
    std::cout << "RESULT rotation " << GetParam()
              << " expected_q=(0, 0, " << expected_z << ", " << expected_w << ")"
              << " obtained_q=(" << x << ", " << y << ", " << z << ", " << w << ")"
              << " angle_error=" << angle_error
              << " quat_norm=" << norm
              << std::endl;

    EXPECT_LE(angle_error, kAngleTolerance);
    EXPECT_NEAR(norm, 1.0, kNormTolerance);
    expect_component("angular_velocity.x", state->angular_velocity()->x(), 0.0);
    expect_component("angular_velocity.y", state->angular_velocity()->y(), 0.0);
    expect_component("angular_velocity.z", state->angular_velocity()->z(), 1.0);
    EXPECT_EQ(engine_.get_iteration_count(), static_cast<uint64_t>(kTicks));
    EXPECT_NEAR(engine_.get_simulation_time(), kDuration, kTimeTolerance);
    EXPECT_NEAR(state->sim_time(), kDuration, kTimeTolerance);
    expect_preserved(state);
}

TEST_P(ZeroForceIntegrationTest, VehicleAtRestKeepsPose) {
    const auto* state = run(0.0, 0.0, 0.0, 0.0, 0.0, 0.0, false);
    ASSERT_NE(state, nullptr);
    ASSERT_NE(state->position(), nullptr);
    ASSERT_NE(state->orientation(), nullptr);

    const double x = state->orientation()->x();
    const double y = state->orientation()->y();
    const double z = state->orientation()->z();
    const double w = state->orientation()->w();
    const double angle_error = quaternion_angle_error(x, y, z, w, 0.0, 0.0, 0.0, 1.0);

    std::cout << std::setprecision(9);
    std::cout << "RESULT rest " << GetParam()
              << " expected_pos=(0, 0, 0) obtained_pos=("
              << state->position()->x() << ", " << state->position()->y() << ", " << state->position()->z()
              << ") orientation_error=" << angle_error
              << " engine_time=" << engine_.get_simulation_time()
              << " state_time=" << state->sim_time()
              << std::endl;

    expect_component("position.x", state->position()->x(), 0.0);
    expect_component("position.y", state->position()->y(), 0.0);
    expect_component("position.z", state->position()->z(), 0.0);
    EXPECT_LE(angle_error, kAngleTolerance);
    EXPECT_EQ(engine_.plugin_count(), 0u);
    EXPECT_GT(engine_.get_simulation_time(), 0.0);
    EXPECT_NEAR(engine_.get_simulation_time(), kDuration, kTimeTolerance);
    EXPECT_NEAR(state->sim_time(), kDuration, kTimeTolerance);
    EXPECT_EQ(engine_.get_iteration_count(), static_cast<uint64_t>(kTicks));
    expect_preserved(state);
}

TEST_P(ZeroForceIntegrationTest, OppositeForcePluginsCoast) {
    const auto* state = run(10.0, 0.0, 0.0, 0.0, 0.0, 0.0, true);
    ASSERT_NE(state, nullptr);
    ASSERT_NE(state->position(), nullptr);
    ASSERT_NE(state->velocity(), nullptr);

    std::cout << std::setprecision(9);
    std::cout << "RESULT opposite_forces " << GetParam()
              << " expected_pos=(10, 0, 0) obtained_pos=("
              << state->position()->x() << ", " << state->position()->y() << ", " << state->position()->z()
              << ") expected_vel=(10, 0, 0) obtained_vel=("
              << state->velocity()->x() << ", " << state->velocity()->y() << ", " << state->velocity()->z()
              << ") plugins=" << engine_.plugin_count()
              << " plugin_ticks=" << engine_.plugin_execution_count()
              << " engine_time=" << engine_.get_simulation_time()
              << " state_time=" << state->sim_time()
              << std::endl;

    EXPECT_EQ(engine_.plugin_count(), 2u);
    EXPECT_EQ(engine_.plugin_execution_count(), static_cast<uint64_t>(kTicks * 2));
    expect_component("position.x", state->position()->x(), 10.0);
    expect_component("position.y", state->position()->y(), 0.0);
    expect_component("position.z", state->position()->z(), 0.0);
    expect_component("velocity.x", state->velocity()->x(), 10.0);
    expect_component("velocity.y", state->velocity()->y(), 0.0);
    expect_component("velocity.z", state->velocity()->z(), 0.0);
    EXPECT_EQ(engine_.get_iteration_count(), static_cast<uint64_t>(kTicks));
    EXPECT_NEAR(engine_.get_simulation_time(), kDuration, kTimeTolerance);
    EXPECT_NEAR(state->sim_time(), kDuration, kTimeTolerance);
    expect_preserved(state);
}

INSTANTIATE_TEST_SUITE_P(
    Integrators,
    ZeroForceIntegrationTest,
    ::testing::Values("euler", "runge_kutta_4", "verlet"));
