// Run on the low-frequency overlay worker, never on the force or render path.
std::atomic<bool> g_sampleLight{false};
std::atomic<int> g_sceneLight{-1};
HWND foregroundGame() {
    HWND w=GetForegroundWindow();
    DWORD pid=0;
    RECT r{};
    if(!w || !GetWindowThreadProcessId(w,&pid) || pid!=GetCurrentProcessId() ||
       IsIconic(w) || GetWindow(w,GW_OWNER) || !GetClientRect(w,&r) ||
       r.right<480 || r.bottom<270) return nullptr;
    return w;
}
void sampleLight(uint64_t age) {
    static wb::dash::Light light;
    static uint64_t next=0;
    static HWND last=nullptr;
    const auto now=GetTickCount64();
    if(now<next) return;
    next=now+150;
    HWND w=age<300 && g_sampleLight.load() ? foregroundGame() : nullptr;
    if(w!=last || !w) { light.reset(); last=w; g_sceneLight=-1; }
    if(!w) return;
    RECT r{};
    constexpr int xy[5][2]={{48,42},{64,39},{55,49},{73,46},{42,36}};
    COLORREF rgb=CLR_INVALID;
    if(GetClientRect(w,&r)) {
        const auto& pos=xy[light.index];
        if(HDC dc=GetDC(w)) {
            rgb=GetPixel(dc,r.right*pos[0]/100,r.bottom*pos[1]/100);
            ReleaseDC(w,dc);
        }
    }
    if(rgb==CLR_INVALID || GetForegroundWindow()!=w) {
        light.reset(); g_sceneLight=-1; return;
    }
    const double l=light.push((54*GetRValue(rgb)+183*GetGValue(rgb)+19*GetBValue(rgb))/256);
    const bool valid=light.n==5 && *std::max_element(light.samples,light.samples+5)>0;
    g_sceneLight=valid?int(std::lround(100*l)):-1;
}
