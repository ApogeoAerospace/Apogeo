#include "plugin_api.h"

#include <nlohmann/json.hpp>

/**
 * @file constant_force_plugin.cpp
 * @brief Test plugin that emits a configured constant force and torque.
 *
 * Two instances with equal and opposite vectors cancel in the host sum.
 * An unconfigured instance emits a huge load so a missed configure fails
 * the coasting tests instead of looking like a silent zero.
 */

namespace {

struct ConstantForceInstance {
    bool configured = false;
    float force_x = 1.0e6f;
    float force_y = 1.0e6f;
    float force_z = 1.0e6f;
    float torque_x = 1.0e6f;
    float torque_y = 1.0e6f;
    float torque_z = 1.0e6f;
};

void read_vector(const nlohmann::json& json, const char* key, float& x, float& y, float& z) {
    if (!json.contains(key) || !json[key].is_object()) {
        return;
    }
    const auto& value = json[key];
    x = static_cast<float>(value.value("x", 0.0));
    y = static_cast<float>(value.value("y", 0.0));
    z = static_cast<float>(value.value("z", 0.0));
}

void write_vector(PluginVector3* output, float x, float y, float z) {
    if (output == nullptr) {
        return;
    }
    output->x = x;
    output->y = y;
    output->z = z;
}

} // namespace

extern "C" {

PLUGIN_EXPORT PluginHandle plugin_create_instance() {
    return reinterpret_cast<PluginHandle>(new ConstantForceInstance());
}

PLUGIN_EXPORT int32_t plugin_configure(PluginHandle handle, const char* json_params) {
    auto* instance = reinterpret_cast<ConstantForceInstance*>(handle);
    if (instance == nullptr || json_params == nullptr) {
        return -1;
    }

    try {
        const nlohmann::json json = nlohmann::json::parse(json_params);
        read_vector(json, "force", instance->force_x, instance->force_y, instance->force_z);
        read_vector(json, "torque", instance->torque_x, instance->torque_y, instance->torque_z);
        instance->configured = true;
        return 0;
    } catch (const std::exception&) {
        return -1;
    }
}

PLUGIN_EXPORT int32_t plugin_tick(PluginHandle handle, PluginTickData* data) {
    auto* instance = reinterpret_cast<ConstantForceInstance*>(handle);
    if (instance == nullptr || data == nullptr) {
        return -1;
    }

    write_vector(data->output_force, instance->force_x, instance->force_y, instance->force_z);
    write_vector(data->force_out, instance->force_x, instance->force_y, instance->force_z);
    write_vector(data->output_torque, instance->torque_x, instance->torque_y, instance->torque_z);
    write_vector(data->torque_out, instance->torque_x, instance->torque_y, instance->torque_z);
    return instance->configured ? 0 : 1;
}

PLUGIN_EXPORT void plugin_destroy_instance(PluginHandle handle) {
    delete reinterpret_cast<ConstantForceInstance*>(handle);
}

} // extern "C"
