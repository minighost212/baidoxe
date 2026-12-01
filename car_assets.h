#pragma once

#include <array>
#include <cstdio>
#include <memory>
#include <string>

#include <glm/glm.hpp>

#include "obj_model.h"
#include "vehicle_models.h"

class ImportedCarFleet {
public:
    static constexpr int COUNT = vehicle_models::IMPORTED_COUNT;

    // Parse, colour, normalise and upload every car in `directory`. Returns
    // false if any single model failed to load (the others still work).
    bool initialise(const std::string& directory) {
        bool allOk = true;
        for (int i = 0; i < COUNT; ++i) {
            const vehicle_models::Model model = static_cast<vehicle_models::Model>(
                static_cast<int>(vehicle_models::Model::Imported1) + i);
            const std::string path = directory + "car-" + std::to_string(i + 1) + ".obj";

            auto car = std::make_unique<ObjModel>();
            // Showroom meshes have per-vertex normals and no useful materials.
            if (!car->load(path, {}, true)) {
                std::fprintf(stderr, "[cars] failed to load '%s'\n", path.c_str());
                allOk = false;
                continue;
            }
            car->classifyVehicleMaterials();
            car->normaliseVehicle(vehicle_models::specFor(model).length);
            car->upload();
            cars_[static_cast<std::size_t>(i)] = std::move(car);
        }
        return allOk;
    }

    bool has(vehicle_models::Model model) const {
        const int index = vehicle_models::importedIndex(model);
        return index >= 0 && cars_[static_cast<std::size_t>(index)] != nullptr;
    }

   
    void render(Renderer& renderer, vehicle_models::Model model,
                const glm::mat4& transform, const glm::vec3& bodyColor,
                float wheelRoll = 0.0f, float steer = 0.0f) const {
        const int index = vehicle_models::importedIndex(model);
        if (index < 0) return;
        const std::unique_ptr<ObjModel>& car = cars_[static_cast<std::size_t>(index)];
        if (car) car->render(renderer, transform, bodyColor, wheelRoll, steer);
    }

private:
    std::array<std::unique_ptr<ObjModel>, COUNT> cars_{};
};
