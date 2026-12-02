#pragma once

#include "ImportedSceneData.h"

namespace Hazel::Import
{
CookedTexture DecodeBasisTexture(const uint8_t *source, size_t bytes, size_t retainedBudget, const Cancel &cancel);
}
