#pragma once

#include "Platform/InfraredProbe.h"

#include <string>

namespace telaviva::host {

// --probe-infrared <outfile> [seconds] [replicate|stretch]: diagnostic run of the infrared sensor, run before any XAML
// or WinRT initialization. Writes a UTF-8 text report (no BOM) to outFile: the frame source groups, the infrared
// pairing of each color camera with its reason, the open result with the HRESULT, and one line per delivered Gray8
// frame with the CPU detector result and confidence, then a summary. It never writes frames or pixel data, uploads
// nothing and never drives the illuminator. Returns 0 when the report is written, 4 when outFile cannot be written,
// and 5 when an exception stopped the run (the exception is written to the report).
int runProbeInfrared(const std::wstring& outFile, int seconds, ProbePreprocessing preprocessing);

}  // namespace telaviva::host
