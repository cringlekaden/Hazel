#pragma once

#include "Hazel/Assets/CookedTexture.h"

namespace Hazel::Import
{
CookedTexture DecodeBasisTexture(const uint8_t *source, size_t bytes, size_t retainedBudget);
}
