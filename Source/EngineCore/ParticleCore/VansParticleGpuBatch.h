#pragma once
#include "VansParticleInstanceData.h"
#include <memory>
#include <limits>
#include <vector>

namespace VansGraphics
{
struct alignas(16) VansParticleBirthRecord
{
    glm::vec4 positionSize;
    glm::vec4 velocityAngle;
    glm::vec4 color;
    glm::vec4 timing; // lifetime, initial age, random scalar, expiry relative to page
};
static_assert(sizeof(VansParticleBirthRecord)==64);

// Shared by all material outputs, frame slots and views. No per-step CPU point array.
struct VansParticleBirthPage
{
    std::vector<VansParticleBirthRecord> records;
    // Optional per-birth spin (radians/sec) and sampled fade durations.
    std::vector<glm::vec4> styles;
    uint32_t StorageRecords() const { return uint32_t(records.size()+(styles.size()+3)/4); }
    std::uint64_t firstIdentity=0;
    std::vector<float> expires;
    std::vector<std::uint64_t> identities;
    std::uint64_t Identity(size_t i) const {return identities.empty() ? firstIdentity+i : identities[i];}
    glm::vec3 center{0},meanVelocity{0};
    float maxInitialAge=0,shortestLife=std::numeric_limits<float>::max(),longestLife=0;
};

struct VansParticleGpuBatch
{
    std::shared_ptr<const VansParticleBirthPage> page;
    std::shared_ptr<const struct VansParticleProgram> program;
    uint32_t alive=0;
    bool Visible(size_t index) const {return age<page->records[index].timing.w;}
    float age=0, lifetime=0, integratedSeconds=0, alpha=1;
    glm::vec3 velocityChange{0},displacement{0};
    float firstStep=-1;
    float velocityScale=1, sizeScale=1, angleDegrees=0, sprite=0;
    glm::vec4 colorScale{1},colorOffset{0};
    glm::vec3 Center() const {return page->center+page->meanVelocity*integratedSeconds+displacement;}
    VansParticleInstanceData Sample(std::size_t index) const;
    // Conservative frame interval for texture residency. False means keep the full sheet.
    bool FrameRange(glm::vec2& range) const;
};

struct VansParticlePointSample
{
    glm::vec3 position{},velocity{};
    float size=0,alpha=0,age=0,lifetime=0;
};
}
