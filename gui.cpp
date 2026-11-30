#include "gui.h"
#include "usb.h"
#include "icon/icon.xpm"

wxIMPLEMENT_APP(MyApp);

static const size_t GIF_CAPTURE_MAX_FRAMES = 300;
static const int GIF_CAPTURE_INTERVAL_MS = 100;
static const int CAPTURE_STATUS_TIMEOUT_MS = 4000;

bool MyApp::OnInit()
{
	// open config settings, get previous window position and size
	wxConfig *config = new wxConfig("phazerville_screencapture", "Paul");
	const long screen_x = wxSystemSettings::GetMetric(wxSYS_SCREEN_X);
	const long screen_y = wxSystemSettings::GetMetric(wxSYS_SCREEN_Y);
	long w = config->Read("w", 360);
	if (w < 150) w = 150;
	if (w > screen_x / 2) w = screen_x / 2;
	long h = config->Read("h", 240);
	if (h < 120) h = 120;
	if (h > screen_y / 2) h = screen_y / 2;
	long x = config->Read("x", screen_x / 2 - w / 2);
	long y = config->Read("y", screen_y / 2 - h / 2);
	srand(getpid() + time(NULL));
	// create main window
	MyFrame *main_window = new MyFrame(x, y, w, h, config);
	main_window->Show(true);
	return true;
}

int MyApp::OnExit()
{
	quit_all_threads = true;
	return 0;
}

MyFrame::MyFrame(long x, long y, long w, long h, wxConfig *c) :
	wxFrame(NULL, wxID_ANY, "Phazerville Screen Capture", wxPoint(x, y), wxSize(w, h)),
	menuScale(NULL),
	menuColor(NULL),
	gifRecordingMenuItem(NULL),
	recording(false),
	recordingScale(1),
	recordingColor(COLOR_WHITE)
{
	// get the scale setting
	config = c;
	scale = config->Read("s", 3);
	if (scale < 1) scale = 1;
	else if (scale > MAX_SCALE) scale = MAX_SCALE;
	color = COLOR_WHITE;
	// create the GUI
	wxMenu *menuFile = new wxMenu;
	menuFile->Append(wxID_EXIT);
	wxMenu *menuEdit = new wxMenu;
	menuEdit->Append(wxID_COPY);
	menuScale = new wxMenu;
	for (unsigned int i=1; i <= MAX_SCALE; i++) {
		char buf[4];
		snprintf(buf, sizeof(buf), "%uX", i);
		menuScale->AppendRadioItem(ID_SCALE1 + i - 1, buf);
	}
	menuScale->Check(ID_SCALE1 + scale - 1, true);
	menuColor = new wxMenu;
	menuColor->AppendRadioItem(ID_COLOR1, "White");
	menuColor->AppendRadioItem(ID_COLOR2, "Pale");
	menuColor->AppendRadioItem(ID_COLOR3, "Random");
	wxMenu *menuCapture = new wxMenu;
#ifdef MACOS
	const char *shortcutPrefix = "Cmd";
#else
	const char *shortcutPrefix = "Ctrl";
#endif
	menuCapture->Append(ID_CAPTURE_IMAGE,
		wxString::Format("Image\t%s-Shift-S", shortcutPrefix));
	gifRecordingMenuItem = menuCapture->Append(ID_TOGGLE_GIF_RECORDING,
		wxString::Format("Start Recording GIF\t%s-Shift-R", shortcutPrefix));
	wxMenuBar *menuBar = new wxMenuBar;
	menuBar->Append(menuFile, "&File");
	menuBar->Append(menuEdit, "&Edit");
	menuBar->Append(menuScale, "&Scale");
	menuBar->Append(menuColor, "&Color");
	menuBar->Append(menuCapture, "&Capture");
	SetMenuBar(menuBar);
	wxAcceleratorEntry accelerators[] = {
		wxAcceleratorEntry(wxACCEL_CMD | wxACCEL_SHIFT, 'S', ID_CAPTURE_IMAGE),
		wxAcceleratorEntry(wxACCEL_CMD | wxACCEL_SHIFT, 'R', ID_TOGGLE_GIF_RECORDING)
	};
	SetAcceleratorTable(wxAcceleratorTable(2, accelerators));
	CreateStatusBar();
	SetStatusText("For Science");
	SetIcon(wxIcon(icon_xpm));
	wxPanel *panel = new wxPanel(this, wxID_ANY);
	panel->SetDoubleBuffered(true);
	memset(framebuffer, 0, sizeof(framebuffer));
	memset(&currentRaw, 0xFF, sizeof(currentRaw));
	bitmap = new wxStaticBitmap(panel, wxID_ANY,
		wxImage((128+MARGIN*2)*scale, (64+MARGIN*2)*scale, framebuffer, true));
	// set up GUI events to run functions
	Bind(wxEVT_THREAD, &MyFrame::OnRawData, this, ID_RAW_DATA);
	Bind(wxEVT_MENU, &MyFrame::OnCopy, this, wxID_COPY);
	Bind(wxEVT_MENU, &MyFrame::OnCaptureImage, this, ID_CAPTURE_IMAGE);
	Bind(wxEVT_MENU, &MyFrame::OnToggleGifRecording, this, ID_TOGGLE_GIF_RECORDING);
	Bind(wxEVT_COMMAND_MENU_SELECTED, &MyFrame::OnScale, this, ID_SCALE1,
		ID_SCALE1 + MAX_SCALE - 1);
	Bind(wxEVT_COMMAND_MENU_SELECTED, &MyFrame::OnColor, this, ID_COLOR1, ID_COLOR3);
	Bind(wxEVT_MENU, &MyFrame::OnExit, this, wxID_EXIT);
	recordingTimer.SetOwner(this, ID_GIF_RECORDING_TIMER);
	Bind(wxEVT_TIMER, &MyFrame::OnRecordingTimer, this, ID_GIF_RECORDING_TIMER);
	statusTimer.SetOwner(this, ID_STATUS_TIMER);
	Bind(wxEVT_TIMER, &MyFrame::OnStatusTimer, this, ID_STATUS_TIMER);
	Bind(wxEVT_CLOSE_WINDOW, &MyFrame::OnClose, this);
	// start the USB device detection thread
	USB_Device_Detect_Thread *t = new USB_Device_Detect_Thread(this);
	t->Run();
}

// from javascript at https://eh2k.github.io/%E2%96%A1%E2%97%8F/display.html
static bool getPixel(const uint8_t *data, size_t x, size_t y)
{
	return ((data[x + (y / 8) * 128] & (1 << (y & 7))) == 0) ? true : false;
}

static bool writeGifBytes(wxFile& file, const uint8_t *bytes, size_t length)
{
	return file.Write(bytes, static_cast<wxFileOffset>(length)) ==
		static_cast<wxFileOffset>(length);
}

class GifSubBlockWriter
{
public:
	explicit GifSubBlockWriter(wxFile& output) : file(output), length(0) {}

	bool WriteByte(uint8_t byte)
	{
		block[length++] = byte;
		return length < sizeof(block) || Flush();
	}

	bool Flush()
	{
		if (!length) return true;
		const uint8_t blockLength = static_cast<uint8_t>(length);
		if (!writeGifBytes(file, &blockLength, 1) ||
			!writeGifBytes(file, block, length)) return false;
		length = 0;
		return true;
	}

private:
	wxFile& file;
	uint8_t block[255];
	size_t length;
};

class GifBitWriter
{
public:
	explicit GifBitWriter(GifSubBlockWriter& output) :
		blocks(output), bits(0), bitCount(0) {}

	bool WriteCode(uint16_t code, unsigned int codeWidth)
	{
		bits |= static_cast<uint32_t>(code) << bitCount;
		bitCount += codeWidth;
		while (bitCount >= 8) {
			if (!blocks.WriteByte(static_cast<uint8_t>(bits))) return false;
			bits >>= 8;
			bitCount -= 8;
		}
		return true;
	}

	bool Finish(wxFile& file)
	{
		if (bitCount && !blocks.WriteByte(static_cast<uint8_t>(bits))) return false;
		if (!blocks.Flush()) return false;
		const uint8_t terminator = 0;
		return writeGifBytes(file, &terminator, 1);
	}

private:
	GifSubBlockWriter& blocks;
	uint32_t bits;
	unsigned int bitCount;
};

static bool writeGifFrame(wxFile& file, const RawScreenData& frame,
	size_t scale)
{
	const size_t width = (128 + MARGIN * 2) * scale;
	const size_t height = (64 + MARGIN * 2) * scale;
	const uint8_t control[] = {0x21, 0xF9, 0x04, 0x04, 0x0A, 0x00, 0x00, 0x00};
	uint8_t descriptor[] = {
		0x2C, 0x00, 0x00, 0x00, 0x00,
		static_cast<uint8_t>(width), static_cast<uint8_t>(width >> 8),
		static_cast<uint8_t>(height), static_cast<uint8_t>(height >> 8), 0x00
	};
	const uint8_t minimumCodeSize = 2;
	if (!writeGifBytes(file, control, sizeof(control)) ||
		!writeGifBytes(file, descriptor, sizeof(descriptor)) ||
		!writeGifBytes(file, &minimumCodeSize, 1)) return false;

	GifSubBlockWriter blocks(file);
	GifBitWriter codes(blocks);
	const uint16_t clearCode = 4;
	const uint16_t endCode = 5;
	if (!codes.WriteCode(clearCode, 3)) return false;
	std::unordered_map<uint32_t, uint16_t> dictionary;
	dictionary.reserve(4090);
	uint16_t nextCode = 6;
	unsigned int codeWidth = 3;
	uint16_t prefix = 0;
	bool havePrefix = false;
	const size_t margin = MARGIN * scale;

	for (size_t y = 0; y < height; y++) {
		for (size_t x = 0; x < width; x++) {
			uint16_t pixel = 0;
			if (x >= margin && x < margin + 128 * scale &&
				y >= margin && y < margin + 64 * scale) {
				const size_t deviceX = (x - margin) / scale;
				const size_t deviceY = (y - margin) / scale;
				if (!getPixel(frame.buf, deviceX, deviceY)) pixel = 1;
			}
			if (!havePrefix) {
				prefix = pixel;
				havePrefix = true;
				continue;
			}

			const uint32_t key = (static_cast<uint32_t>(prefix) << 8) | pixel;
			std::unordered_map<uint32_t, uint16_t>::const_iterator found =
				dictionary.find(key);
			if (found != dictionary.end()) {
				prefix = found->second;
				continue;
			}

			if (!codes.WriteCode(prefix, codeWidth)) return false;
			if (nextCode < 4096) {
				dictionary[key] = nextCode++;
				if (nextCode > (1U << codeWidth) && codeWidth < 12) codeWidth++;
			} else {
				if (!codes.WriteCode(clearCode, codeWidth)) return false;
				dictionary.clear();
				nextCode = 6;
				codeWidth = 3;
			}
			prefix = pixel;
		}
	}

	return havePrefix && codes.WriteCode(prefix, codeWidth) &&
		codes.WriteCode(endCode, codeWidth) && codes.Finish(file);
}

static bool saveAnimatedGif(const wxString& path,
	const std::vector<RawScreenData>& frames, size_t scale, uint32_t color)
{
	if (frames.empty()) return false;
	wxFile file(path, wxFile::write);
	if (!file.IsOpened()) return false;

	const size_t width = (128 + MARGIN * 2) * scale;
	const size_t height = (64 + MARGIN * 2) * scale;
	const uint8_t header[] = {
		'G', 'I', 'F', '8', '9', 'a',
		static_cast<uint8_t>(width), static_cast<uint8_t>(width >> 8),
		static_cast<uint8_t>(height), static_cast<uint8_t>(height >> 8),
		0xF0, 0x00, 0x00,
		0x00, 0x00, 0x00,
		static_cast<uint8_t>(color >> 16),
		static_cast<uint8_t>(color >> 8),
		static_cast<uint8_t>(color)
	};
	const uint8_t loopExtension[] = {
		0x21, 0xFF, 0x0B, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0',
		0x03, 0x01, 0x00, 0x00, 0x00
	};
	if (!writeGifBytes(file, header, sizeof(header)) ||
		!writeGifBytes(file, loopExtension, sizeof(loopExtension))) return false;

	for (size_t i = 0; i < frames.size(); i++) {
		if (!writeGifFrame(file, frames[i], scale)) return false;
	}
	const uint8_t trailer = 0x3B;
	return writeGifBytes(file, &trailer, 1) && file.Close();
}

static wxString makeCapturePath(const wxString& extension, size_t scale)
{
	const wxString desktop =
		wxStandardPaths::Get().GetUserDir(wxStandardPaths::Dir_Desktop);
	if (desktop.empty()) return wxString();

	const wxString base = wxString("phazerville_capture_") +
		wxDateTime::Now().Format("%Y%m%d_%H%M%S") +
		wxString::Format("_%ux", static_cast<unsigned int>(scale));
	wxFileName filename(desktop, base, extension);
	unsigned int suffix = 2;
	while (filename.FileExists()) {
		filename.SetName(base + wxString::Format("_%u", suffix++));
	}
	return filename.GetFullPath();
}

void MyFrame::OnRawData(wxThreadEvent& event)
{
	RawScreenData data = event.GetPayload<RawScreenData>();
	currentRaw = data;
	char linebuffer[128*MAX_SCALE*3];
	const size_t fb_linelen = (128 + MARGIN * 2) * scale * 3;
	const size_t top_margin = fb_linelen * MARGIN * scale;
	const size_t left_margin = MARGIN * scale * 3;
	for (size_t y=0; y < 64; y++) {
		char *p = linebuffer;
		for (size_t x=0; x < 128; x++) {
			uint32_t c = getPixel(data.buf, x, y) ? 0 : color;
			for (size_t i=0; i < scale; i++) {
				*p++ = c >> 16;
				*p++ = c >> 8;
				*p++ = c;
			}
		}
		size_t offset = y * fb_linelen * scale + top_margin;
		for (size_t i=0; i < scale; i++) {
			memcpy(framebuffer + offset + i * fb_linelen + left_margin,
				linebuffer, 128 * scale * 3);
		}
	}
	bitmap->SetBitmap(wxImage((128+MARGIN*2)*scale, (64+MARGIN*2)*scale, framebuffer, true));
}

void MyFrame::OnCopy(wxCommandEvent& event)
{
	wxInitAllImageHandlers();
	wxClipboard *clipboard = wxClipboard::Get();
	if (clipboard && clipboard->Open()) {
		printf("Copy to clipboard\n");
		wxBitmapDataObject *data = new wxBitmapDataObject(wxBitmap(
			wxImage((128+MARGIN*2)*scale, (64+MARGIN*2)*scale, framebuffer, true)));
		clipboard->SetData(data);
		clipboard->Close();
	}
}

void MyFrame::OnCaptureImage(wxCommandEvent& event)
{
	wxInitAllImageHandlers();
	const wxString path = makeCapturePath("png", scale);
	if (path.empty()) {
		wxMessageBox("Could not locate the Desktop folder.", "Capture Error",
			wxOK | wxICON_ERROR, this);
		return;
	}
	wxImage image((128 + MARGIN * 2) * scale,
		(64 + MARGIN * 2) * scale, framebuffer, true);
	if (!image.SaveFile(path, wxBITMAP_TYPE_PNG)) {
		wxMessageBox("Could not save the image to:\n" + path, "Capture Error",
			wxOK | wxICON_ERROR, this);
		return;
	}
	ShowCaptureSavedStatus(path);
}

void MyFrame::OnToggleGifRecording(wxCommandEvent& event)
{
	if (recording) StopGifRecording();
	else StartGifRecording();
}

void MyFrame::StartGifRecording()
{
	recordingFrames.clear();
	recordingScale = scale;
	recordingColor = color;
	recordingFrames.push_back(currentRaw);
	recordingStopwatch.Start();
	statusTimer.Stop();
	recording = true;
	if (!recordingTimer.Start(GIF_CAPTURE_INTERVAL_MS)) {
		recording = false;
		recordingFrames.clear();
		wxMessageBox("Could not start GIF recording.", "Capture Error",
			wxOK | wxICON_ERROR, this);
		return;
	}

	for (size_t i = 0; i < MAX_SCALE; i++)
		menuScale->Enable(ID_SCALE1 + i, false);
	for (int id = ID_COLOR1; id <= ID_COLOR3; id++)
		menuColor->Enable(id, false);
#ifdef MACOS
	gifRecordingMenuItem->SetItemLabel("Stop Recording GIF\tCmd-Shift-R");
#else
	gifRecordingMenuItem->SetItemLabel("Stop Recording GIF\tCtrl-Shift-R");
#endif
	SetStatusText("Recording GIF (maximum 30 seconds)");
}

void MyFrame::StopGifRecording()
{
	if (!recording) return;
	recording = false;
	recordingTimer.Stop();
	for (size_t i = 0; i < MAX_SCALE; i++)
		menuScale->Enable(ID_SCALE1 + i, true);
	for (int id = ID_COLOR1; id <= ID_COLOR3; id++)
		menuColor->Enable(id, true);
#ifdef MACOS
	gifRecordingMenuItem->SetItemLabel("Start Recording GIF\tCmd-Shift-R");
#else
	gifRecordingMenuItem->SetItemLabel("Start Recording GIF\tCtrl-Shift-R");
#endif

	const wxString path = makeCapturePath("gif", recordingScale);
	if (path.empty()) {
		recordingFrames.clear();
		wxMessageBox("Could not locate the Desktop folder.", "Capture Error",
			wxOK | wxICON_ERROR, this);
		return;
	}
	if (!saveAnimatedGif(path, recordingFrames, recordingScale, recordingColor)) {
		wxRemoveFile(path);
		recordingFrames.clear();
		wxMessageBox("Could not save the animated GIF to:\n" + path,
			"Capture Error", wxOK | wxICON_ERROR, this);
		return;
	}
	recordingFrames.clear();
	ShowCaptureSavedStatus(path);
}

void MyFrame::OnRecordingTimer(wxTimerEvent& event)
{
	if (!recording) return;
	if (recordingFrames.size() < GIF_CAPTURE_MAX_FRAMES)
		recordingFrames.push_back(currentRaw);
	if (recordingFrames.size() >= GIF_CAPTURE_MAX_FRAMES ||
		recordingStopwatch.Time() >= GIF_CAPTURE_MAX_FRAMES * GIF_CAPTURE_INTERVAL_MS) {
		StopGifRecording();
	}
}

void MyFrame::OnStatusTimer(wxTimerEvent& event)
{
	if (recording) SetStatusText("Recording GIF (maximum 30 seconds)");
	else SetStatusText("For Science");
}

void MyFrame::ShowCaptureSavedStatus(const wxString& path)
{
	const wxFileName filename(path);
	SetStatusText("Saved to Desktop/" + filename.GetFullName());
	if (!statusTimer.Start(CAPTURE_STATUS_TIMEOUT_MS, true))
		wxLogWarning("Could not start capture status timeout.");
}

void MyFrame::OnClose(wxCloseEvent& event)
{
	if (recording) StopGifRecording();
	statusTimer.Stop();
	event.Skip();
}

void MyFrame::OnScale(wxCommandEvent& event)
{
	unsigned int newscale = event.GetId() - ID_SCALE1 + 1;
	printf("scale event, newscale = %u\n", newscale);
	if (newscale < 1 || newscale > MAX_SCALE) return;
	scale = newscale;
	memset(framebuffer, 0, sizeof(framebuffer));
	bitmap->SetBitmap(wxImage((128+MARGIN*2)*scale, (64+MARGIN*2)*scale, framebuffer, true));
}

void MyFrame::OnColor(wxCommandEvent& event)
{
	switch (event.GetId()) {
	  case ID_COLOR1:
		color = COLOR_WHITE;
		break;
	  case ID_COLOR2:
		color = COLOR_PALE;
		break;
	  case ID_COLOR3:
		uint8_t r = rand() % 156 + 100;
		uint8_t g = rand() % 156 + 100;
		uint8_t b = rand() % 156 + 100;
		color = (r << 16) | (g << 8) | b;
		break;
	}
}

MyFrame::~MyFrame()
{
	quit_all_threads = true;
	wxSize size = GetSize();
	config->Write("w", size.GetWidth());
	config->Write("h", size.GetHeight());
	wxPoint pos = GetScreenPosition();
	config->Write("x", pos.x);
	config->Write("y", pos.y);
	config->Write("s", scale);
	config->Flush();
}
 
void MyFrame::OnExit(wxCommandEvent& event)
{
	quit_all_threads = true;
	Unlink();  // Unbind(wxEVT_THREAD, &MyFrame::OnRawData);
#ifdef MACOS
	usleep(50000);
#endif
	Close(true);
}
 
