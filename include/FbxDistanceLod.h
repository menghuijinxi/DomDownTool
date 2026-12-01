#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "nlohmann/json_fwd.hpp"

namespace DownTool
{
inline constexpr double kDefaultSphereErrorMeters = 0.5;

template <typename Value>
class FbxDistanceRule
{
public:
    FbxDistanceRule() = default;
    FbxDistanceRule(double radiusMeters, Value value)
        : radiusMeters_(radiusMeters), value_(value) {}

    double GetRadiusMeters() const { return radiusMeters_; }
    void SetRadiusMeters(double value) { radiusMeters_ = value; }
    Value GetValue() const { return value_; }
    void SetValue(Value value) { value_ = value; }
    bool operator==(const FbxDistanceRule&) const = default;

protected:
    double radiusMeters_ = 0.;
    Value value_{};
};

using FbxDistanceLodRule = FbxDistanceRule<uint32_t>;
using FbxSphereErrorRule = FbxDistanceRule<double>;

class FbxDistanceLod
{
public:
    const std::vector<FbxDistanceLodRule>& GetTextureRules() const { return textureRules_; }
    void SetTextureRules(const std::vector<FbxDistanceLodRule>& value) { textureRules_ = value; }
    const std::vector<FbxDistanceLodRule>& GetTriangleRules() const { return triangleRules_; }
    void SetTriangleRules(const std::vector<FbxDistanceLodRule>& value) { triangleRules_ = value; }
    const std::vector<FbxSphereErrorRule>& GetSphereErrorRules() const
    {
        return sphereErrorRules_;
    }
    void SetSphereErrorRules(const std::vector<FbxSphereErrorRule>& value)
    {
        sphereErrorRules_ = value;
    }
    bool operator==(const FbxDistanceLod&) const = default;

    uint32_t ResolveTextureSize(double distanceMeters, uint32_t baseSize) const;
    uint32_t ResolveMaximumTriangles(double distanceMeters, uint32_t baseBudget) const;
    double ResolveSphereErrorMeters(double distanceMeters) const;
    std::string Validate() const;

protected:
    std::vector<FbxDistanceLodRule> textureRules_;
    std::vector<FbxDistanceLodRule> triangleRules_;
    std::vector<FbxSphereErrorRule> sphereErrorRules_;
};

FbxDistanceLod DefaultFbxDistanceLod();
nlohmann::json FbxDistanceLodToJson(const FbxDistanceLod& settings);
std::optional<FbxDistanceLod> FbxDistanceLodFromJson(const nlohmann::json& json);
}
