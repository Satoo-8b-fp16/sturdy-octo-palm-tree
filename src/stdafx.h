#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

// Match the working foo_dotmatrix_display SDK include pattern.
// foobar2000+atl.h pulls in the public SDK declarations, including the
// visualisation stream interfaces used by this component.
#include <helpers/foobar2000+atl.h>
#include <helpers/atl-misc.h>

#include <algorithm>
#include <cmath>
#include <vector>
