// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "fps.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

class FgngStatus {
  static constexpr time_t kMaxAge = 5;
  int app = -1;
  long long flips = 0;
  time_t sampled = 0;
  time_t advanced = 0;

public:
  FpsReading sample(int pid, time_t now, const char *status) {
    const char *count = strstr(status, "\nflips_seen=");
    const char *rates = strstr(status, "\ngame_fps=");
    long long current = 0;
    FpsReading fps{};
    char end;

    if (pid <= 0 || !strstr(status, "\nstate=running\n") || !count || !rates ||
        sscanf(count, "\nflips_seen=%18lld%c", &current, &end) != 2 ||
        end != '\n' || current <= 0 ||
        sscanf(rates, "\ngame_fps=%6f shown_fps=%6f%c", &fps.native, &fps.shown,
               &end) != 3 ||
        end != '\n' ||
        !(fps.native > 0 && fps.shown > fps.native &&
          fps.shown <= kFpsCeiling)) {
      *this = {};
      return {};
    }

    if (pid != app || current < flips || now < sampled ||
        now - sampled > kMaxAge)
      advanced = 0;
    else if (current > flips)
      advanced = now;

    app = pid;
    flips = current;
    sampled = now;

    return advanced && now - advanced <= kMaxAge ? fps : FpsReading{};
  }
};
