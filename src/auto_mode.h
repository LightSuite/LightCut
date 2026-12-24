#pragma once
#include "core/cli.h"

namespace lc {
int run_auto(const Cli& c);  // 0 bien, 1 bien con advertencias, 2 error
int print_usage(const Cli& c, bool ok);
}
