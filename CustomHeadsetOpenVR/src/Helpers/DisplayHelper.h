#pragma once

// Find a display matching width×height and return its position. Returns true if found.
bool FindDisplayPosition(int width, int height, int edidVendorId, int edidProductId, int* x, int* y);

// Get precise refresh rate from xrandr modeline (Linux only). Returns Hz or 0.
double GetPreciseRefreshRate(int nativeWidth, int nativeHeight);