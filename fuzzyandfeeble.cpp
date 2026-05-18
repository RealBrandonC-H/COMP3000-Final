#define NOMINMAX //for min & max function
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#include <wbemidl.h> //for WMI
#include <comdef.h> //for WMI
#include <algorithm> //for transform function
#include <fstream>
#include <sstream>
#include <vector>

struct BenchmarkStruct {
    std::string partNumber;
    std::string brand;
    std::string model;
    int rank = 0;
};

struct MatchResult {
    std::string detectedName;
    BenchmarkStruct matched;
    bool found = false;
    int totalInDb = 0;
};




struct Url {
    std::string host;
    std::string path;
    std::string port;
};

static Url ParseUrl(const std::string& URL)
{
    Url url;
    url.port = "80";
    std::string stripped = URL;

    auto schemeEnd = stripped.find("://");
    if (schemeEnd != std::string::npos)
        stripped = stripped.substr(schemeEnd + 3);

    auto slashPos = stripped.find('/');
    if (slashPos == std::string::npos) {
        url.host = stripped;
        url.path = "/";
    }
    else {
        url.host = stripped.substr(0, slashPos);
        url.path = stripped.substr(slashPos);
    }

    auto colonPos = url.host.find(':');
    if (colonPos != std::string::npos) {
        url.port = url.host.substr(colonPos + 1);
        url.host = url.host.substr(0, colonPos);
    }
    return url;
}

static std::string HttpGet(const std::string& URL)
{
    Url url = ParseUrl(URL);

    addrinfo hints{}, * res = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    if (getaddrinfo(url.host.c_str(), url.port.c_str(), &hints, &res) != 0)
        throw std::runtime_error("DNS resolution failed for: " + url.host);

    SOCKET sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock == INVALID_SOCKET) {
        freeaddrinfo(res);
        throw std::runtime_error("Failed to create socket");
    }

    if (connect(sock, res->ai_addr, static_cast<int>(res->ai_addrlen)) != 0) {
        freeaddrinfo(res);
        closesocket(sock);
        throw std::runtime_error("Connection failed to: " + url.host);
    }
    freeaddrinfo(res);

    std::string request =
        "GET " + url.path + " HTTP/1.1\r\n"
        "Host: " + url.host + "\r\n"
        "User-Agent: cpp-csv-reader/1.0\r\n"
        "Accept: */*\r\n"
        "Connection: close\r\n"
        "\r\n";

    send(sock, request.c_str(), static_cast<int>(request.size()), 0);

    std::string response;
    char buffer[4096];
    int bytesRead = 0;
    while ((bytesRead = recv(sock, buffer, sizeof(buffer) - 1, 0)) > 0) {
        buffer[bytesRead] = '\0';
        response += buffer;
    }
    closesocket(sock);

    auto headerEnd = response.find("\r\n\r\n");
    if (headerEnd == std::string::npos)
        throw std::runtime_error("Bad HTTP response from: " + URL);

    return response.substr(headerEnd + 4);
}

static bool DownloadToFile(const std::string& url, const std::string& filepath)
{
    try {
        std::string body = HttpGet(url);
        std::ofstream f(filepath, std::ios::binary);
        if (!f.is_open()) return false;
        f.write(body.c_str(), body.size());
        return true;
    }
    catch (...) {
        return false;
    }
}



static std::vector <std::string> SplitCSVRow(const std::string& line) {
    std::vector <std::string> fields;
    std::string field;

    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];

        if (c == ',') {
            fields.push_back(field);
            field.clear();
        }
        else {
            field += c;
        }
    }
    fields.push_back(field);
    return fields;
}


static std::vector <BenchmarkStruct> LoadCSV(const std::string& filepath) {
    std::vector <BenchmarkStruct> entries;
    std::ifstream file(filepath);
    if (!file.is_open()) return entries;

    std::string line;
    bool csvHeader = true;

    while (std::getline(file, line)) {

        if (csvHeader) {
            csvHeader = false;
            continue;
        }
        if (line.empty()) continue;

        auto cols = SplitCSVRow(line);
        if (cols.size() < 5) continue;

        BenchmarkStruct e;
        e.partNumber = cols[1];
        e.brand = cols[2];
        e.model = cols[3];

        try {
            e.rank = std::stoi(cols[4]);
        }
        catch (...) {
            e.rank = 0;
        }

        if (!e.model.empty() && e.rank > 0)
            entries.push_back(std::move(e));
    }
    return entries;
}


static std::string ToLower(const std::string& s) {
    std::string r(s);
    std::transform(r.begin(), r.end(), r.begin(),
        [](unsigned char c) {
            return (char)std::tolower(c);
        });
    return r;
}


static std::string KillIrrelevant(const std::string& s) {
    std::string r = ToLower(s);

    for (std::string& tok : std::vector <std::string>{
        "(r)","(tm)","(c)","(R)","(TM)","(C)","cpu","processor","quad-core","dual-core","six-core","eight-core","twelve-core","16-core","12-core","10-core","8-core","6-core","4-core","2-core"," apu","(r) graphics","graphics"
        }) {
        size_t pos;
        while ((pos = r.find(tok)) != std::string::npos)
            r.erase(pos, tok.size());
    }

    auto pos = r.find('@');
    if (pos != std::string::npos) r = r.substr(0, pos);

    std::string out;
    bool lastSpace = false;
    for (char c : r) {
        if (c == ' ') {
            if (!lastSpace && !out.empty()) out += ' ';
            lastSpace = true;
        }
        else {
            out += c;
            lastSpace = false;
        }
    }
    return out;
}

static std::vector <std::string> Tokenize(const std::string& s) {
    std::vector <std::string> tokens;
    std::istringstream ss(s);
    std::string tok;
    while (ss >> tok) tokens.push_back(tok);
    return tokens;
}


static float Match(const std::string& detected,
    const std::string& candidate) {
    std::string nd = KillIrrelevant(detected);
    std::string nc = KillIrrelevant(candidate);

    if (nd == nc) return 1.0f;

    auto tA = Tokenize(nd);
    auto tB = Tokenize(nc);
    if (tA.empty() || tB.empty()) return 0.0f;

    int matches = 0;
    for (const auto& t : tA) {
        if (!t.empty() && std::find(tB.begin(), tB.end(), t) != tB.end())
            ++matches;
    }

    int unionSz = (int)(tA.size() + tB.size()) - matches;
    float jaccard = unionSz > 0 ? float(matches) / float(unionSz) : 0.0f;


    float miniMatch = 0.0f;
    if (!nc.empty() && nd.find(nc) != std::string::npos) miniMatch = 0.3f;
    if (!nd.empty() && nc.find(nd) != std::string::npos) miniMatch = 0.25f;

    return std::min(1.0f, jaccard + miniMatch);
}


static MatchResult FindBestMatch(const std::string& detected,
    const std::vector <BenchmarkStruct>& db) {
    MatchResult res;
    res.detectedName = detected;
    res.totalInDb = (int)db.size();

    //exact matches
    if (db.empty() || detected.empty()) return res; {
        std::string detTrimmed = detected;
        std::string detLow = ToLower(detTrimmed);

        for (const auto& e : db) {
            if (!e.partNumber.empty()) {
                std::string pnLow = ToLower(e.partNumber);
                if (pnLow == detLow) {
                    res.matched = e;
                    res.found = true;
                    return res;
                }
            }
        }
    }

    //assumed matches
    float bestScore = 0.2f;
    int bestIdx = -1;

    for (int i = 0; i < (int)db.size(); ++i) {
        std::string candidate = db[i].brand + " " + db[i].model;
        float score = Match(detected, candidate);

        float scoreModel = Match(detected, db[i].model);
        score = std::max(score, scoreModel);

        if (!db[i].partNumber.empty()) {
            std::string pnLow = ToLower(db[i].partNumber);
            if (ToLower(detected).find(pnLow) != std::string::npos)
                score = std::max(score, 0.85f);
        }

        if (score > bestScore) {
            bestScore = score;
            bestIdx = i;
        }
    }

    if (bestIdx >= 0) {
        res.matched = db[bestIdx];
        res.found = true;
    }
    return res;
}

//Many null pointers thanks to microsoft :)
class WMISession { //connect to internal windows server
    IWbemLocator* pLoc = nullptr;
    IWbemServices* pSvc = nullptr;
    bool ready = false;

public:
    WMISession() {
        HRESULT hr;

        hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(hr)) return;

        hr = CoInitializeSecurity(
            nullptr, -1, nullptr, nullptr,
            RPC_C_AUTHN_LEVEL_DEFAULT,
            RPC_C_IMP_LEVEL_IMPERSONATE,
            nullptr, EOAC_NONE, nullptr);
        if (FAILED(hr) && hr != RPC_E_TOO_LATE) return;

        hr = CoCreateInstance(
            CLSID_WbemLocator, nullptr,
            CLSCTX_INPROC_SERVER,
            IID_IWbemLocator,
            reinterpret_cast <LPVOID*> (&pLoc));
        if (FAILED(hr)) return;

        hr = pLoc->ConnectServer(
            _bstr_t(L"ROOT\\CIMV2"),
            nullptr, nullptr, nullptr, 0, nullptr, nullptr, &pSvc);
        if (FAILED(hr)) return;

        hr = CoSetProxyBlanket(
            pSvc,
            RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
            RPC_C_AUTHN_LEVEL_CALL,
            RPC_C_IMP_LEVEL_IMPERSONATE,
            nullptr, EOAC_NONE);
        if (FAILED(hr)) return;

        ready = true;
    }

    ~WMISession() {
        if (pSvc) pSvc->Release();
        if (pLoc) pLoc->Release();
        CoUninitialize();
    }

    std::vector <std::vector <std::string>> Query( //open a query to windows server
        const std::wstring& wql,
        const std::vector <std::wstring>& props) {
        std::vector <std::vector <std::string>> rows;
        if (!ready || !pSvc) return rows;

        IEnumWbemClassObject* pEnum = nullptr;
        HRESULT hr = pSvc->ExecQuery(
            _bstr_t(L"WQL"),
            _bstr_t(wql.c_str()), WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &pEnum);
        if (FAILED(hr) || !pEnum) return rows;

        IWbemClassObject* pObj = nullptr;
        ULONG returned = 0;

        while (pEnum->Next(WBEM_INFINITE, 1, &pObj, &returned) == S_OK) {
            std::vector < std::string > row;
            for (const auto& prop : props) {
                VARIANT vt;
                VariantInit(&vt);
                std::string val;
                if (SUCCEEDED(pObj->Get(prop.c_str(), 0, &vt, nullptr, nullptr))) {
                    if (vt.vt == VT_BSTR && vt.bstrVal) {
                        int len = WideCharToMultiByte(
                            CP_UTF8, 0, vt.bstrVal, -1,
                            nullptr, 0, nullptr, nullptr);
                        if (len > 0) {
                            std::string s(len, '\0');
                            WideCharToMultiByte(
                                CP_UTF8, 0, vt.bstrVal, -1, &
                                s[0], len, nullptr, nullptr);
                            if (!s.empty() && s.back() == '\0')
                                s.pop_back();
                            val = s;
                        }
                    }
                    else if (vt.vt == VT_UI4 || vt.vt == VT_I4) {
                        val = std::to_string(vt.lVal);
                    }
                    else if (vt.vt == VT_UI8 || vt.vt == VT_I8) {
                        val = std::to_string(vt.llVal);
                    }
                }
                VariantClear(&vt);
                row.push_back(val);
            }
            rows.push_back(row);
            pObj->Release();
        }
        pEnum->Release();
        return rows;
    }

    bool IsReady() const {
        return ready;
    }
};


static std::string DetectCPU(WMISession& wmi) {
    auto rows = wmi.Query(
        L"SELECT Name FROM Win32_Processor", {
          L"Name"
        });
    if (!rows.empty() && !rows[0].empty()) return rows[0][0];
    return "";
}

static std::vector < std::string > DetectGPUs(WMISession& wmi) {
    auto rows = wmi.Query(
        L"SELECT Name FROM Win32_VideoController", {
          L"Name"
        });
    std::vector < std::string > gpus;
    for (auto& row : rows)
        if (!row.empty() && !row[0].empty())
            gpus.push_back(row[0]);
    return gpus;
}

struct RAMStick {
    std::string partNumber;
    std::string manufacturer;
    std::string speed;
    std::string capacity;
    std::string memType;
};

static std::vector <RAMStick> DetectRAM(WMISession& wmi) {
    auto rows = wmi.Query(
        L"SELECT PartNumber, Manufacturer, Speed, Capacity, SMBIOSMemoryType "
        L"FROM Win32_PhysicalMemory", {
          L"PartNumber",
          L"Manufacturer",
          L"Speed",
          L"Capacity",
          L"SMBIOSMemoryType"
        });

    std::vector <RAMStick> sticks;
    for (auto& row : rows) {
        RAMStick s;
        if (row.size() >= 5) {
            s.partNumber = row[0];
            s.manufacturer = row[1];
            s.speed = row[2];
            s.capacity = row[3];
            s.memType = row[4];
        }
        sticks.push_back(s);
    }
    return sticks;
}


static std::string RAMinfoFusion(const RAMStick& s) {
    if (!s.partNumber.empty() && s.partNumber != "Unknown")
        return s.partNumber;

    std::string desc = s.manufacturer + " ";

    //24 = DDR3 26 = DDR4, 30 = LPDDR4, 34 = DDR5, 35 = LPDDR5
    int memTypeCode = 0;
    try {
        memTypeCode = std::stoi(s.memType);
    }
    catch (...) {}
    if (memTypeCode == 34 || memTypeCode == 35) desc += "DDR5 ";
    else if (memTypeCode == 26 || memTypeCode == 30) desc += "DDR4 ";
    else if (memTypeCode == 24) desc += "DDR3 ";
    else desc += "DDR ";

    if (!s.speed.empty()) desc += s.speed + " ";


    if (!s.capacity.empty()) {
        try {
            long long bytes = std::stoll(s.capacity);
            long long gb = bytes / (1024LL * 1024 * 1024);
            desc += std::to_string(gb) + "GB";
        }
        catch (...) {}
    }
    return desc;
}


struct ReportSections {
    std::string cpu;
    std::string gpu;
    std::string ram;
};

static std::string BuildCPUSection(
    WMISession& wmi,
    const std::vector<BenchmarkStruct>& cpuDb) {

    std::ostringstream out;
    const std::string divideLine(45, '=');

    auto RankLabel = [](int rank, int total) -> std::string {
        if (rank <= 0) return "N/A";
        std::string s = "#" + std::to_string(rank);
        if (total > 0) s += " of " + std::to_string(total);
        return s;
        };

    out << divideLine << "\r\n"
        << "  CPU BENCHMARK RANKING\r\n"
        << divideLine << "\r\n\r\n";

    std::string cpuName = DetectCPU(wmi);
    if (cpuName.empty()) {
        out << "  Could not detect CPU via WMI.\r\n";
    }
    else {
        out << "  Detected :\r\n  " << cpuName << "\r\n\r\n";
        if (cpuDb.empty()) {
            out << "  Database :\r\n  CPU_UserBenchmarks.csv\r\n  not found.\r\n";
        }
        else {
            MatchResult m = FindBestMatch(cpuName, cpuDb);
            if (m.found) {
                out << "  Matched  :\r\n  " << m.matched.brand
                    << " " << m.matched.model << "\r\n\r\n"
                    << "  Rank     :\r\n  "
                    << RankLabel(m.matched.rank, m.totalInDb) << "\r\n";
            }
            else {
                out << "  Matched  :\r\n  (no match found)\r\n";
            }
        }
    }
    return out.str();
}

static std::string BuildGPUSection(
    WMISession& wmi,
    const std::vector<BenchmarkStruct>& gpuDb) {

    std::ostringstream out;
    const std::string divideLine(45, '=');

    auto RankLabel = [](int rank, int total) -> std::string {
        if (rank <= 0) return "N/A";
        std::string s = "#" + std::to_string(rank);
        if (total > 0) s += " of " + std::to_string(total);
        return s;
        };

    out << divideLine << "\r\n"
        << "  GPU BENCHMARK RANKING\r\n"
        << divideLine << "\r\n\r\n";

    auto gpuNames = DetectGPUs(wmi);
    if (gpuNames.empty()) {
        out << "  Could not detect any GPU via WMI.\r\n";
    }
    else {
        for (size_t gi = 0; gi < gpuNames.size(); ++gi) {

            out << "  Detected :\r\n  " << gpuNames[gi] << "\r\n\r\n";
            if (gpuDb.empty()) {
                out << "  Database :\r\n  GPU_UserBenchmarks.csv\r\n  not found.\r\n";
            }
            else {
                MatchResult m = FindBestMatch(gpuNames[gi], gpuDb);
                if (m.found) {
                    out << "  Matched  :\r\n  " << m.matched.brand
                        << " " << m.matched.model << "\r\n\r\n"
                        << "  Rank     :\r\n  "
                        << RankLabel(m.matched.rank, m.totalInDb) << "\r\n";
                }
                else {
                    out << "  Matched  :\r\n  (no match found)\r\n";
                }
            }
            if (gi + 1 < gpuNames.size()) out << "\r\n";
        }
    }
    return out.str();
}

static std::string BuildRAMSection(
    WMISession& wmi,
    const std::vector<BenchmarkStruct>& ramDb) {

    std::ostringstream out;
    const std::string divideLine(45, '=');

    auto RankLabel = [](int rank, int total) -> std::string {
        if (rank <= 0) return "N/A";
        std::string s = "#" + std::to_string(rank);
        if (total > 0) s += " of " + std::to_string(total);
        return s;
        };

    out << divideLine << "\r\n"
        << "  RAM BENCHMARK RANKING\r\n"
        << divideLine << "\r\n\r\n";

    auto ramSticks = DetectRAM(wmi);
    if (ramSticks.empty()) {
        out << "  Could not detect RAM via WMI.\r\n";
    }
    else {
        std::vector<RAMStick> unique;
        for (const auto& stick : ramSticks) {
            bool dup = false;
            for (const auto& u : unique) {
                if (!stick.partNumber.empty() &&
                    ToLower(u.partNumber) == ToLower(stick.partNumber)) {
                    dup = true;
                    break;
                }
            }
            if (!dup) unique.push_back(stick);
        }

        for (size_t ri = 0; ri < unique.size(); ++ri) {

            const auto& stick = unique[ri];
            std::string desc = RAMinfoFusion(stick);

            std::string displayName = stick.manufacturer.empty() ?
                "(unknown manufacturer)" : stick.manufacturer;
            if (!stick.partNumber.empty() && stick.partNumber != "Unknown")
                displayName += "\r\n  PN: " + stick.partNumber;

            int speedMhz = 0;
            long long capGB = 0;
            try { speedMhz = std::stoi(stick.speed); }
            catch (...) {}
            try {
                long long bytes = std::stoll(stick.capacity);
                capGB = bytes / (1024LL * 1024 * 1024);
            }
            catch (...) {}

            if (speedMhz > 0) displayName += "\r\n  " + std::to_string(speedMhz) + " MHz";
            if (capGB > 0)    displayName += "\r\n  " + std::to_string(capGB) + " GB";

            out << "  Detected :\r\n  " << displayName << "\r\n\r\n";

            if (ramDb.empty()) {
                out << "  Database :\r\n  RAM_UserBenchmarks.csv\r\n  not found.\r\n";
            }
            else {
                MatchResult m = FindBestMatch(desc, ramDb);
                if (capGB < 4) {
                    out << "  Matched  :\r\n  (RAM under 4GB Obsolete and not Aggregated)\r\n\r\n"
                        << "  Rank     :\r\n  "
                        << RankLabel(0, m.totalInDb);
                }
                else if (m.found) {
                    out << "  Matched  :\r\n  " << m.matched.brand
                        << " " << m.matched.model << "\r\n\r\n"
                        << "  Rank     :\r\n  "
                        << RankLabel(m.matched.rank, m.totalInDb) << "\r\n";
                }
                else {
                    out << "  Matched  :\r\n  (no match found)\r\n";
                }
            }
            if (ri + 1 < unique.size()) out << "\r\n";
        }
    }
    return out.str();
}


static ReportSections BuildReport(
    WMISession& wmi,
    const std::vector<BenchmarkStruct>& cpuDb,
    const std::vector<BenchmarkStruct>& gpuDb,
    const std::vector<BenchmarkStruct>& ramDb) {

    ReportSections s;
    s.cpu = BuildCPUSection(wmi, cpuDb);
    s.gpu = BuildGPUSection(wmi, gpuDb);
    s.ram = BuildRAMSection(wmi, ramDb);
    return s;
}


static HWND g_hEdit[3] = { nullptr, nullptr, nullptr };
static HWND g_hWnd = nullptr;
static HBRUSH g_hDarkBrush = nullptr;


static HWND g_hMenuTitle = nullptr;
static HWND g_hMenuSub = nullptr;
static HWND g_hStartBtn = nullptr;
static HWND g_hMarkBtn = nullptr;
static HWND g_hLastScanLabel = nullptr;


enum AppState { STATE_MENU, STATE_SCANNING, STATE_RUNNING };
static AppState g_appState = STATE_MENU;


static std::vector<BenchmarkStruct> g_cpuDb;
static std::vector<BenchmarkStruct> g_gpuDb;
static std::vector<BenchmarkStruct> g_ramDb;
static ReportSections               g_report;


static HFONT g_hFontTitle = nullptr;
static HFONT g_hFontSub = nullptr;
static HFONT g_hFontBtn = nullptr;
static HFONT g_hFontMono = nullptr;

#define ID_START_BTN  1001
#define ID_MARK_BTN   1002
#define WM_SCAN_DONE   (WM_APP + 1)
#define WM_UPDATE_DONE (WM_APP + 2)

static const COLORREF COL_BG = RGB(28, 28, 28);  // dark grey
static const COLORREF COL_TEXT = RGB(255, 255, 255);  // white text
static const COLORREF COL_BTN_NORM = RGB(0, 120, 215);  // button col
static const COLORREF COL_BTN_HOT = RGB(0, 90, 170);  // pressed col
static const COLORREF COL_BTN_SCAN = RGB(60, 60, 60);
static const COLORREF COL_BTN2_NORM = RGB(0, 120, 215);  // CSV button
static const COLORREF COL_BTN2_HOT = RGB(0, 90, 170);  // CSV pressed

const wchar_t* CLASS_NAME = L"HWRankerWindow";


static const char* LAST_PRESSED_FILE = "last_pressed.txt";

static time_t LoadLastPressedTime() {
    std::ifstream f(LAST_PRESSED_FILE);
    if (!f.is_open()) return 0;
    long long t = 0;
    f >> t;
    return static_cast<time_t>(t);
}

static void SaveLastPressedTime(time_t t) {
    std::ofstream f(LAST_PRESSED_FILE);
    if (f.is_open()) f << static_cast<long long>(t);
}

static std::wstring FormatTimeSince(time_t t) {
    if (t == 0) return L"Last pressed: Never";
    time_t now = ::time(nullptr);
    long long diff = static_cast<long long>(::difftime(now, t));
    if (diff < 0) diff = 0;

    long long secs = diff % 60;
    long long mins = (diff / 60) % 60;
    long long hrs = (diff / 3600) % 24;
    long long days = diff / 86400;

    wchar_t buf[128];
    if (days > 0)
        swprintf(buf, 128, L"Last pressed: %lld day%ls, %lldh %lldm ago",
            days, days == 1 ? L"" : L"s", hrs, mins);
    else if (hrs > 0)
        swprintf(buf, 128, L"Last pressed: %lldh %lldm %llds ago", hrs, mins, secs);
    else if (mins > 0)
        swprintf(buf, 128, L"Last pressed: %lldm %llds ago", mins, secs);
    else
        swprintf(buf, 128, L"Last pressed: %llds ago", secs);

    return std::wstring(buf);
}


static DWORD WINAPI ScanThreadProc(LPVOID) {
    WMISession wmi;
    g_report = BuildReport(wmi, g_cpuDb, g_gpuDb, g_ramDb);
    PostMessage(g_hWnd, WM_SCAN_DONE, 0, 0);
    return 0;
}


static DWORD WINAPI UpdateThreadProc(LPVOID)
{
    struct CsvSource {
        const char* url;
        const char* file;
    };

    static const CsvSource sources[] = {
        { "http://www.userbenchmark.com/resources/download/csv/CPU_UserBenchmarks.csv", "CPU_UserBenchmarks.csv" },
        { "http://www.userbenchmark.com/resources/download/csv/GPU_UserBenchmarks.csv", "GPU_UserBenchmarks.csv" },
        { "http://www.userbenchmark.com/resources/download/csv/RAM_UserBenchmarks.csv", "RAM_UserBenchmarks.csv" },
    };

    bool allOk = true;
    for (const auto& src : sources) {
        if (!DownloadToFile(src.url, src.file))
            allOk = false;
    }


    g_cpuDb = LoadCSV("CPU_UserBenchmarks.csv");
    g_gpuDb = LoadCSV("GPU_UserBenchmarks.csv");
    g_ramDb = LoadCSV("RAM_UserBenchmarks.csv");

    PostMessage(g_hWnd, WM_UPDATE_DONE, allOk ? 1 : 0, 0);
    return 0;
}


static void ShowEdits(bool visible) {
    int cmd = visible ? SW_SHOW : SW_HIDE;
    for (int i = 0; i < 3; ++i)
        if (g_hEdit[i]) ShowWindow(g_hEdit[i], cmd);
}


static void ShowMenu(bool visible) {
    int cmd = visible ? SW_SHOW : SW_HIDE;
    if (g_hMenuTitle)    ShowWindow(g_hMenuTitle, cmd);
    if (g_hMenuSub)      ShowWindow(g_hMenuSub, cmd);
    if (g_hStartBtn)     ShowWindow(g_hStartBtn, cmd);
    if (g_hMarkBtn)      ShowWindow(g_hMarkBtn, cmd);
    if (g_hLastScanLabel)ShowWindow(g_hLastScanLabel, cmd);
}


static void LayoutMenuControls(HWND hWnd) {
    RECT rc;
    GetClientRect(hWnd, &rc);
    int W = rc.right - rc.left;
    int H = rc.bottom - rc.top;


    const int titleH = 50, subH = 36, btnH = 52, btnW = 220;
    const int labelH = 20, markBtnH = 40, markBtnW = 220;
    const int gap1 = 16, gap2 = 32, gap3 = 16, gap4 = 8;
    const int blockH = titleH + gap1 + subH + gap2 + btnH
        + gap3 + labelH + gap4 + markBtnH;
    int y = (H - blockH) / 2;
    if (y < 20) y = 20;

    int pad = W / 8;

    if (g_hMenuTitle)
        MoveWindow(g_hMenuTitle, pad, y, W - 2 * pad, titleH, TRUE);

    if (g_hMenuSub)
        MoveWindow(g_hMenuSub, pad, y + titleH + gap1, W - 2 * pad, subH, TRUE);

    int btnY = y + titleH + gap1 + subH + gap2;
    if (g_hStartBtn) {
        int bx = (W - btnW) / 2;
        MoveWindow(g_hStartBtn, bx, btnY, btnW, btnH, TRUE);
    }

    int labelY = btnY + btnH + gap3;
    if (g_hLastScanLabel) {
        MoveWindow(g_hLastScanLabel, pad, labelY, W - 2 * pad, labelH, TRUE);
    }

    int markBtnY = labelY + labelH + gap4;
    if (g_hMarkBtn) {
        int bx = (W - markBtnW) / 2;
        MoveWindow(g_hMarkBtn, bx, markBtnY, markBtnW, markBtnH, TRUE);
    }
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {


    case WM_SIZE: {
        RECT rc;
        GetClientRect(hWnd, &rc);
        int totalW = rc.right - rc.left;
        int h = rc.bottom - rc.top;

        if (g_appState == STATE_RUNNING) {
            int colW = totalW / 3;
            int colW2 = totalW - 2 * colW;
            if (g_hEdit[0]) MoveWindow(g_hEdit[0], rc.left, rc.top, colW, h, TRUE);
            if (g_hEdit[1]) MoveWindow(g_hEdit[1], rc.left + colW, rc.top, colW, h, TRUE);
            if (g_hEdit[2]) MoveWindow(g_hEdit[2], rc.left + 2 * colW, rc.top, colW2, h, TRUE);
        }
        else {
            LayoutMenuControls(hWnd);
        }
        return 0;
    }


    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, COL_TEXT);
        SetBkColor(hdc, COL_BG);
        return (LRESULT)g_hDarkBrush;
    }


    case WM_DRAWITEM: {
        DRAWITEMSTRUCT* dis = (DRAWITEMSTRUCT*)lParam;


        auto DrawBtn = [&](COLORREF normCol, COLORREF hotCol) {
            bool pressed = (dis->itemState & ODS_SELECTED) != 0;
            bool disabled = (dis->itemState & ODS_DISABLED) != 0;

            COLORREF face = disabled ? COL_BTN_SCAN
                : pressed ? hotCol
                : normCol;

            HBRUSH br = CreateSolidBrush(face);
            FillRect(dis->hDC, &dis->rcItem, br);
            DeleteObject(br);

            HPEN pen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
            HPEN old = (HPEN)SelectObject(dis->hDC, pen);
            RECT r = dis->rcItem;
            MoveToEx(dis->hDC, r.left, r.top, nullptr);
            LineTo(dis->hDC, r.right - 1, r.top);
            LineTo(dis->hDC, r.right - 1, r.bottom - 1);
            LineTo(dis->hDC, r.left, r.bottom - 1);
            LineTo(dis->hDC, r.left, r.top);
            SelectObject(dis->hDC, old);
            DeleteObject(pen);

            SetTextColor(dis->hDC, COL_TEXT);
            SetBkMode(dis->hDC, TRANSPARENT);
            if (g_hFontBtn) SelectObject(dis->hDC, g_hFontBtn);
            wchar_t txt[64];
            GetWindowTextW(dis->hwndItem, txt, 64);
            DrawTextW(dis->hDC, txt, -1, &dis->rcItem,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            if (dis->itemState & ODS_FOCUS)
                DrawFocusRect(dis->hDC, &dis->rcItem);
            };

        if (dis->CtlID == ID_START_BTN) {
            DrawBtn(COL_BTN_NORM, COL_BTN_HOT);
            return TRUE;
        }
        if (dis->CtlID == ID_MARK_BTN) {
            DrawBtn(COL_BTN2_NORM, COL_BTN2_HOT);
            return TRUE;
        }
        break;
    }


    case WM_COMMAND: {
        if (LOWORD(wParam) == ID_START_BTN &&
            HIWORD(wParam) == BN_CLICKED &&
            g_appState == STATE_MENU)
        {
            g_appState = STATE_SCANNING;
            SetWindowTextW(g_hStartBtn, L"Scanning hardware\u2026");
            EnableWindow(g_hStartBtn, FALSE);
            InvalidateRect(g_hStartBtn, nullptr, TRUE);

            HANDLE hThread = CreateThread(
                nullptr, 0, ScanThreadProc, nullptr, 0, nullptr);
            if (hThread) CloseHandle(hThread);
        }

        if (LOWORD(wParam) == ID_MARK_BTN &&
            HIWORD(wParam) == BN_CLICKED &&
            g_appState == STATE_MENU)
        {

            EnableWindow(g_hMarkBtn, FALSE);
            SetWindowTextW(g_hMarkBtn, L"Updating\u2026");
            InvalidateRect(g_hMarkBtn, nullptr, TRUE);
            if (g_hLastScanLabel)
                SetWindowTextW(g_hLastScanLabel, L"Downloading CSV files\u2026");

            HANDLE hThread = CreateThread(
                nullptr, 0, UpdateThreadProc, nullptr, 0, nullptr);
            if (hThread) CloseHandle(hThread);
        }
        return 0;
    }


    case WM_SCAN_DONE: {

        const std::string* sections[3] = {
            &g_report.cpu, &g_report.gpu, &g_report.ram };

        for (int i = 0; i < 3; ++i) {
            if (!g_hEdit[i]) continue;
            if (g_hFontMono)
                SendMessage(g_hEdit[i], WM_SETFONT, (WPARAM)g_hFontMono, FALSE);

            int wLen = MultiByteToWideChar(
                CP_UTF8, 0, sections[i]->c_str(), -1, nullptr, 0);
            std::wstring wText(wLen, L'\0');
            MultiByteToWideChar(
                CP_UTF8, 0, sections[i]->c_str(), -1, &wText[0], wLen);
            SetWindowTextW(g_hEdit[i], wText.c_str());
        }


        g_appState = STATE_RUNNING;
        ShowMenu(false);
        ShowEdits(true);


        RECT rc; GetClientRect(hWnd, &rc);
        SendMessage(hWnd, WM_SIZE, 0,
            MAKELPARAM(rc.right - rc.left, rc.bottom - rc.top));
        return 0;
    }

    case WM_UPDATE_DONE: {

        SetWindowTextW(g_hMarkBtn, L"UPDATE CVS FILES");
        InvalidateRect(g_hMarkBtn, nullptr, TRUE);

        time_t now = ::time(nullptr);
        SaveLastPressedTime(now);

        std::wstring labelText = (wParam == 1)
            ? FormatTimeSince(now)
            : (FormatTimeSince(now) + L" (some downloads failed)");
        if (g_hLastScanLabel)
            SetWindowTextW(g_hLastScanLabel, labelText.c_str());
        return 0;
    }

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nShow) {

    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);

    g_cpuDb = LoadCSV("CPU_UserBenchmarks.csv");
    g_gpuDb = LoadCSV("GPU_UserBenchmarks.csv");
    g_ramDb = LoadCSV("RAM_UserBenchmarks.csv");

    g_hDarkBrush = CreateSolidBrush(COL_BG);

    WNDCLASSEX wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = g_hDarkBrush;
    wc.lpszClassName = CLASS_NAME;
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.hIconSm = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassEx(&wc);

    const int WIN_W = 1200;
    const int WIN_H = 700;

    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int posX = (screenW - WIN_W) / 2;
    int posY = (screenH - WIN_H) / 2;

    g_hWnd = CreateWindowEx(
        0, CLASS_NAME,
        L"Hardware Benchmark Ranker",
        WS_OVERLAPPEDWINDOW,
        posX, posY, WIN_W, WIN_H,
        nullptr, nullptr, hInstance, nullptr);

    if (!g_hWnd) return 1;

    RECT rc;
    GetClientRect(g_hWnd, &rc);


    DWORD editStyle = WS_CHILD | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL;
    g_hEdit[0] = CreateWindowEx(WS_EX_CLIENTEDGE, L"EDIT", nullptr, editStyle,
        0, 0, 10, 10, g_hWnd, nullptr, hInstance, nullptr);
    g_hEdit[1] = CreateWindowEx(WS_EX_CLIENTEDGE, L"EDIT", nullptr, editStyle,
        0, 0, 10, 10, g_hWnd, nullptr, hInstance, nullptr);
    g_hEdit[2] = CreateWindowEx(WS_EX_CLIENTEDGE, L"EDIT", nullptr, editStyle,
        0, 0, 10, 10, g_hWnd, nullptr, hInstance, nullptr);


    DWORD lblStyle = WS_CHILD | WS_VISIBLE | SS_CENTER;

    g_hMenuTitle = CreateWindowEx(0, L"STATIC",
        L"HARDWARE BENCHMARKER",
        lblStyle, 0, 0, 10, 10,
        g_hWnd, nullptr, hInstance, nullptr);

    g_hMenuSub = CreateWindowEx(0, L"STATIC",
        L"Detect and rank your CPU, GPU and RAM against an open-source community database.",
        lblStyle | SS_CENTERIMAGE, 0, 0, 10, 10,
        g_hWnd, nullptr, hInstance, nullptr);


    g_hStartBtn = CreateWindowEx(0, L"BUTTON",
        L"RUN BENCHMARK",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        0, 0, 10, 10,
        g_hWnd, (HMENU)(INT_PTR)ID_START_BTN, hInstance, nullptr);


    {
        time_t saved = LoadLastPressedTime();
        std::wstring labelText = FormatTimeSince(saved);
        g_hLastScanLabel = CreateWindowEx(0, L"STATIC",
            labelText.c_str(),
            WS_CHILD | WS_VISIBLE | SS_CENTER,
            0, 0, 10, 10,
            g_hWnd, nullptr, hInstance, nullptr);
    }


    g_hMarkBtn = CreateWindowEx(0, L"BUTTON",
        L"UPDATE CVS FILES",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        0, 0, 10, 10,
        g_hWnd, (HMENU)(INT_PTR)ID_MARK_BTN, hInstance, nullptr);


    g_hFontTitle = CreateFont(
        32, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    g_hFontSub = CreateFont(
        16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");


    g_hFontBtn = CreateFont(
        16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");


    g_hFontMono = CreateFont(
        16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        FIXED_PITCH | FF_MODERN, L"Consolas");
    if (!g_hFontMono)
        g_hFontMono = (HFONT)GetStockObject(SYSTEM_FIXED_FONT);


    if (g_hMenuTitle && g_hFontTitle)
        SendMessage(g_hMenuTitle, WM_SETFONT, (WPARAM)g_hFontTitle, FALSE);
    if (g_hMenuSub && g_hFontSub)
        SendMessage(g_hMenuSub, WM_SETFONT, (WPARAM)g_hFontSub, FALSE);
    if (g_hStartBtn && g_hFontBtn)
        SendMessage(g_hStartBtn, WM_SETFONT, (WPARAM)g_hFontBtn, FALSE);
    if (g_hLastScanLabel && g_hFontSub)
        SendMessage(g_hLastScanLabel, WM_SETFONT, (WPARAM)g_hFontSub, FALSE);
    if (g_hMarkBtn && g_hFontBtn)
        SendMessage(g_hMarkBtn, WM_SETFONT, (WPARAM)g_hFontBtn, FALSE);


    LayoutMenuControls(g_hWnd);

    ShowWindow(g_hWnd, nShow);
    UpdateWindow(g_hWnd);

    MSG msg = {};
    while (GetMessage(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }


    if (g_hFontTitle) DeleteObject(g_hFontTitle);
    if (g_hFontSub)   DeleteObject(g_hFontSub);
    if (g_hFontBtn)   DeleteObject(g_hFontBtn);
    if (g_hFontMono)  DeleteObject(g_hFontMono);
    if (g_hDarkBrush) DeleteObject(g_hDarkBrush);

    WSACleanup();
    return 0;
}
