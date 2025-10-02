#pragma comment(linker,"\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#include <iostream>
#include <string>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "winhttp.lib")

TCHAR szClassName[] = TEXT("Window");

// ========== Azure Relay シグナリング ==========
bool SendSignalToRelay(const std::wstring& host, INTERNET_PORT port,
    const std::wstring& path, const std::wstring& sasToken,
    const std::wstring& message)
{
    HINTERNET hSession = WinHttpOpen(L"P2PClient/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);

    if (!hSession) return false;

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
    if (!hConnect) return false;

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"POST",
        path.c_str(),
        NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE);

    if (!hRequest) return false;

    // 認証ヘッダ（SASトークン）
    std::wstring headers = L"Authorization: " + sasToken + L"\r\n";
    BOOL bResults = WinHttpSendRequest(hRequest,
        headers.c_str(),
        (DWORD)-1,
        (LPVOID)message.c_str(),
        (DWORD)(message.size() * sizeof(wchar_t)),
        (DWORD)(message.size() * sizeof(wchar_t)),
        0);

    if (!bResults) return false;

    WinHttpReceiveResponse(hRequest, NULL);

    // レスポンス読み取り
    DWORD dwSize = 0;
    WinHttpQueryDataAvailable(hRequest, &dwSize);
    if (dwSize > 0) {
        std::wstring resp(dwSize / sizeof(wchar_t), L'\0');
        DWORD dwDownloaded = 0;
        WinHttpReadData(hRequest, &resp[0], dwSize, &dwDownloaded);
        std::wcout << L"Relay Response: " << resp << std::endl;
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return true;
}

// ========== STUN サーバ問い合わせ ==========
struct StunMappedAddress {
    std::string ip;
    int port;
};

StunMappedAddress QueryGoogleSTUN() {
    StunMappedAddress result{ "", 0 };

    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);

    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

    sockaddr_in stunAddr = {};
    stunAddr.sin_family = AF_INET;
    stunAddr.sin_port = htons(19302);
    inet_pton(AF_INET, "74.125.140.127", &stunAddr.sin_addr); // stun.l.google.com

    // 簡略化した STUN Binding Request
    unsigned char stunReq[20] = { 0 };
    stunReq[0] = 0x00; stunReq[1] = 0x01; // Binding Request
    stunReq[2] = 0x00; stunReq[3] = 0x00; // length
    stunReq[4] = 0x21; stunReq[5] = 0x12; stunReq[6] = 0xA4; stunReq[7] = 0x42; // Magic Cookie
    // Transaction ID: 適当に埋める
    for (int i = 8; i < 20; i++) stunReq[i] = (unsigned char)(rand() % 256);

    sendto(sock, (const char*)stunReq, 20, 0, (sockaddr*)&stunAddr, sizeof(stunAddr));

    char buf[512];
    sockaddr_in from;
    int fromLen = sizeof(from);
    int n = recvfrom(sock, buf, sizeof(buf), 0, (sockaddr*)&from, &fromLen);

    if (n > 0) {
        // 簡易パース: XOR-MAPPED-ADDRESS 属性を探す
        for (int i = 20; i + 4 < n; ) {
            uint16_t attrType = (buf[i] << 8) | (buf[i + 1]);
            uint16_t attrLen = (buf[i + 2] << 8) | (buf[i + 3]);
            i += 4;
            if (attrType == 0x0020) { // XOR-MAPPED-ADDRESS
                int family = buf[i + 1];
                uint16_t xport = (buf[i + 2] << 8) | (buf[i + 3]);
                uint32_t xip = (buf[i + 4] << 24) | (buf[i + 5] << 16) | (buf[i + 6] << 8) | (buf[i + 7]);

                uint32_t magic = 0x2112A442;
                uint16_t port = xport ^ (magic >> 16);
                uint32_t ip = htonl(xip ^ magic);

                in_addr addr;
                addr.s_addr = ip;

                char ipStr[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &addr, ipStr, sizeof(ipStr));
                result.ip = ipStr;
                result.port = port;
                break;
            }
            i += attrLen;
        }
    }

    closesocket(sock);
    WSACleanup();
    return result;
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	static HWND hButton;
	static HWND hEdit;
	switch (msg)
	{
	case WM_CREATE:
		hButton = CreateWindow(TEXT("BUTTON"), TEXT("変換"), WS_VISIBLE | WS_CHILD, 0, 0, 0, 0, hWnd, (HMENU)IDOK, ((LPCREATESTRUCT)lParam)->hInstance, 0);
		hEdit = CreateWindowEx(WS_EX_CLIENTEDGE, TEXT("EDIT"), 0, WS_VISIBLE | WS_CHILD | ES_MULTILINE | ES_AUTOHSCROLL | ES_AUTOVSCROLL, 0, 0, 0, 0, hWnd, 0, ((LPCREATESTRUCT)lParam)->hInstance, 0);
		break;
	case WM_SIZE:
		MoveWindow(hButton, 10, 10, 256, 32, TRUE);
		MoveWindow(hEdit, 10, 50, LOWORD(lParam) - 20, HIWORD(lParam) - 60, TRUE);
		break;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDOK)
		{
            std::wcout << L"=== Azure Relay + Google STUN Demo ===\n";

            // 1. Azure Relay 経由でシグナリング送信（仮）
            std::wstring host = L"<YOUR_RELAY_NAMESPACE>.servicebus.windows.net";
            INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
            std::wstring path = L"/<YOUR_HYBRID_CONNECTION>";
            std::wstring sasToken = L"SharedAccessSignature sr=..."; // Azureで取得
            std::wstring message = L"{\"offer\":\"dummy_offer\"}";

            SendSignalToRelay(host, port, path, sasToken, message);

            // 2. Google STUN に問い合わせて外部IP取得
            auto mapped = QueryGoogleSTUN();
            std::cout << "My external address: " << mapped.ip << ":" << mapped.port << std::endl;

            std::cout << "Now exchange this info with peer via Azure Relay, then try UDP hole punching!\n";
		}
		break;
	case WM_DESTROY:
		PostQuitMessage(0);
		break;
	default:
		return DefWindowProc(hWnd, msg, wParam, lParam);
	}
	return 0;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPreInst, LPWSTR pCmdLine, int nCmdShow)
{
	MSG msg;
	WNDCLASS wndclass = {
		CS_HREDRAW | CS_VREDRAW,
		WndProc,
		0,
		0,
		hInstance,
		0,
		LoadCursor(0,IDC_ARROW),
		(HBRUSH)(COLOR_WINDOW + 1),
		0,
		szClassName
	};
	RegisterClass(&wndclass);
	HWND hWnd = CreateWindow(
		szClassName,
		TEXT("Window"),
		WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
		CW_USEDEFAULT,
		0,
		CW_USEDEFAULT,
		0,
		0,
		0,
		hInstance,
		0
	);
	ShowWindow(hWnd, SW_SHOWDEFAULT);
	UpdateWindow(hWnd);
	while (GetMessage(&msg, 0, 0, 0))
	{
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}
	return (int)msg.wParam;
}
