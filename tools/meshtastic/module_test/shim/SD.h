#pragma once
#include "FS.h"
struct SDShim { fs::File open(const char*, const char* = "r") { return fs::File(); } };
inline SDShim SD;
using fs::File;
