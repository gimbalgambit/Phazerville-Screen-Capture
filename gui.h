#pragma once
#include "wx_all.h"
#include <vector>

#define MARGIN 3
#define COLOR_WHITE 0xFFFFFF
#define COLOR_PALE  0xB8F0FF
#define MAX_SCALE 10

class RawScreenData
{
public:
	uint8_t buf[1024];
};

class MyApp : public wxApp
{
public:
	virtual bool OnInit();
	virtual int OnExit();
};

class MyFrame : public wxFrame
{
public:
	MyFrame(long x, long y, long w, long h, wxConfig *c);
	~MyFrame();
private:
	wxStaticBitmap *bitmap;
	wxPanel *panel;
	size_t scale;
	uint32_t color;
	unsigned char framebuffer[((128+MARGIN*2)*MAX_SCALE)*((64+MARGIN*2)*MAX_SCALE)*3];
	wxConfig *config;
	wxMenu *menuScale;
	wxMenu *menuColor;
	wxMenuItem *gifRecordingMenuItem;
	wxTimer recordingTimer;
	wxTimer statusTimer;
	wxStopWatch recordingStopwatch;
	bool recording;
	size_t recordingScale;
	uint32_t recordingColor;
	RawScreenData currentRaw;
	std::vector<RawScreenData> recordingFrames;
	void OnRawData(wxThreadEvent& event);
	void OnCopy(wxCommandEvent& event);
	void OnCaptureImage(wxCommandEvent& event);
	void OnToggleGifRecording(wxCommandEvent& event);
	void OnRecordingTimer(wxTimerEvent& event);
	void OnStatusTimer(wxTimerEvent& event);
	void OnPanelSize(wxSizeEvent& event);
	void OnClose(wxCloseEvent& event);
	void OnScale(wxCommandEvent& event);
	void OnColor(wxCommandEvent& event);
	void OnExit(wxCommandEvent& event);
	void StartGifRecording();
	void StopGifRecording();
	void ShowCaptureSavedStatus(const wxString& path);
	void UpdateScaleForClientSize(const wxSize& size);
	void RenderCurrentFrame();
};

#define ID_RAW_DATA	1
#define ID_SCALE1	2 // +MAX_SCALE more
#define ID_COLOR1	100
#define ID_COLOR2	101
#define ID_COLOR3	102
#define ID_CAPTURE_IMAGE 200
#define ID_TOGGLE_GIF_RECORDING 201
#define ID_GIF_RECORDING_TIMER 202
#define ID_STATUS_TIMER 203
