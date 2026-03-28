#include "DisplayHelper.h"
#include <vector>

#ifdef _WIN32
#include "Windows.h"


class MonitorEnumerator{
public:
	class MonitorInfo{
	public:
		int x, y, width, height;
		int edidVendorId, edidProductId;
	};
	
	std::vector<MonitorInfo> monitors;
private:
	static BOOL CALLBACK MonitorEnumProc(HMONITOR hMonitor, HDC hdcMonitor, LPRECT lprcMonitor, LPARAM dwData){
		MonitorEnumerator* enumerator = (MonitorEnumerator*)dwData;
		MONITORINFOEX mi;
		mi.cbSize = sizeof(mi);
		GetMonitorInfo(hMonitor, &mi);
		enumerator->monitors.push_back({mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top});
		return TRUE;
	}
public:
	void EnumerateMonitors(){
		monitors.clear();
		EnumDisplayMonitors(NULL, NULL, MonitorEnumProc, (LPARAM)this);
	}
};

#endif

#ifdef __linux__
#include <cstdio>
#include <cstring>
#endif


bool FindDisplayPosition(int width, int height, int edidVendorId, int edidProductId, int* x, int* y){
	#ifdef _WIN32
	MonitorEnumerator enumerator;
	enumerator.EnumerateMonitors();
	for(auto& monitor : enumerator.monitors){
		if(monitor.width == width && monitor.height == height){
			*x = monitor.x;
			*y = monitor.y;
			return true;
		}
	}
	#elif __linux__
	// Parse xrandr to find a connected display matching the requested resolution
	FILE* pipe = popen("xrandr 2>/dev/null", "r");
	if(!pipe) return false;
	
	char line[512];
	while(fgets(line, sizeof(line), pipe)){
		if(!strstr(line, " connected ")) continue;
		const char* pos = strstr(line, " connected ");
		if(!pos) continue;
		pos += strlen(" connected ");
		if(strncmp(pos, "primary ", 8) == 0) pos += 8;
		
		int dw = 0, dh = 0, dx = 0, dy = 0;
		if(sscanf(pos, "%dx%d+%d+%d", &dw, &dh, &dx, &dy) == 4){
			if(dw == width && dh == height){
				*x = dx;
				*y = dy;
				pclose(pipe);
				return true;
			}
		}
	}
	pclose(pipe);
	#endif
	return false;
}

double GetPreciseRefreshRate(int nativeWidth, int nativeHeight){
#ifdef __linux__
	// Parse xrandr --verbose modeline for pixel clock and totals:
	//   rate = pixel_clock_hz / (htotal * vtotal)
	FILE* pipe = popen("xrandr --verbose 2>/dev/null", "r");
	if(!pipe) return 0;
	
	char line[512];
	bool foundDisplay = false;
	
	while(fgets(line, sizeof(line), pipe)){
		if(strstr(line, " connected ")) continue;
		
		if(!foundDisplay){
			double pixelClockMHz = 0;
			int modeW = 0, modeH = 0;
			if(sscanf(line, " %dx%d %*s %lfMHz", &modeW, &modeH, &pixelClockMHz) == 3){
				if(modeW == nativeWidth && modeH == nativeHeight && strstr(line, "*current")){
					foundDisplay = true;
					int htotal = 0, vtotal = 0;
					char hline[512], vline[512];
					if(fgets(hline, sizeof(hline), pipe)){
						const char* tp = strstr(hline, "total ");
						if(tp) sscanf(tp + 6, "%d", &htotal);
					}
					if(fgets(vline, sizeof(vline), pipe)){
						const char* tp = strstr(vline, "total ");
						if(tp) sscanf(tp + 6, "%d", &vtotal);
					}
					if(htotal > 0 && vtotal > 0 && pixelClockMHz > 0){
						double rate = (pixelClockMHz * 1e6) / ((double)htotal * (double)vtotal);
						pclose(pipe);
						return rate;
					}
				}
			}
		}
	}
	pclose(pipe);
#endif
	return 0;
}
	