#pragma once

#include "VansClothMaterial.h"

namespace VansEngine::Cloth::Batch
{
// 宽度由内核的运算精度决定，尾数走同一标量公式。
bool Available();
void Aerodynamics(const VansClothTopology::Strain* s,Index groups,const Points& x,
    const glm::vec3* velocity,const glm::vec3* corners,glm::vec3 minimum,glm::vec3 extent,
    const float* scale,float exposure,float drag,float lift,glm::vec3* force,float* slopes);
constexpr unsigned Width=4;
constexpr unsigned BendWidth=8;
bool Bends(const VansClothTopology::Bend* h,Index groups,const float* w,Points& x,float compliance,
    float* lambda,const Points* previous,float damping);
bool Strains(const VansClothTopology::Strain* strain,Index groups,const float* w,Points& x,
    float normal,float shear,glm::vec3* multipliers);
}
