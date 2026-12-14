// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
#include "view.h"

// Static sample data matching the SPEC.md §7 mockups. Used by the M2 build
// (no networking yet) and the host render tests. Arduino-free.
View demoView();
// Demo view with DGX Spark (GB10 unified memory) nv-monitor health populated.
View demoHealthView();
