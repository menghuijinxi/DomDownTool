#pragma once

#include <assimp/scene.h>

#include "include/core/SkColor.h"

namespace DomDownToolPreview
{
inline SkColor FbxSolidMaterialColor(const aiScene& scene, unsigned int index)
{
    if (index < scene.mNumMaterials)
    {
        const aiMaterial& material = *scene.mMaterials[index];
        aiColor3D color;
        if (material.GetTextureCount(aiTextureType_DIFFUSE) == 0 &&
            material.Get(AI_MATKEY_COLOR_DIFFUSE, color) == AI_SUCCESS)
        {
            return SkColor4f{color.r, color.g, color.b, 1.f}.toSkColor();
        }
    }
    return SK_ColorTRANSPARENT;
}
}
