// WB1 uses exact menu keys in a stable order. Never accept arbitrary INI
// sections, bindings, force strength, rotation, pedals or device identifiers.
std::vector<const Item*> setupFields() {
    static const wchar_t* names[]={
        L"Feel.Preset", L"Steering.Gain", L"Steering.GameDeadzoneCompensation",
        L"Steering.SpeedBoost", L"Steering.BoostFullSpeedKmh",
        L"ForceFeedback.Centering", L"ForceFeedback.Damper", L"ForceFeedback.GripLoss",
        L"ForceFeedback.RoadTexture", L"ForceFeedback.ContactDetail",
        L"Simulation.RackFriction", L"Simulation.RackInertia", L"Simulation.WeightTransfer",
        L"Simulation.TyreScrub", L"Simulation.EngineBraking", L"Simulation.ClutchInertia",
        L"Simulation.WetRoads", L"Simulation.KerbKicks", L"Simulation.FrontThump",
        L"Simulation.RearVibration", L"Simulation.ExtensionLight", L"Simulation.SuspensionTexture",
        L"Simulation.SurfaceFeel", L"HUD.Mph", L"HUD.Size", L"HUD.X", L"HUD.Y", L"HUD.ShiftLightAt",
        L"HUD.Opacity", L"HUD.PortraitOpacity", L"HUD.AutoDim", L"HUD.DarkLevel"
    };
    std::vector<const Item*> v;
    for(auto name:names) {
        const Item* found=nullptr;
        for(auto& it:g_items) {
            if(!it.section || !it.key || (it.kind!=ItemKind::Toggle && it.kind!=ItemKind::Number)) continue;
            if(std::wstring(it.section)+L"."+it.key==name) {found=&it;break;}
        }
        if(!found) return {};
        v.push_back(found);
    }
    return v;
}
int setupValue(const Item& i) {
    if(i.kind==ItemKind::Toggle) return *i.flag?1:0;
    return int(std::lround(*i.value*i.scale*std::pow(10.,i.decimals)));
}
bool setupValid(const Item& i,int v) {
    if(i.kind==ItemKind::Toggle) return v==0||v==1;
    double x=v/std::pow(10.,i.decimals);
    return x>=i.lo && x<=i.hi;
}
bool copySetup(const std::string& s) {
    HWND w=foregroundGame();
    if(s.empty() || !w) return false;
    auto mem=GlobalAlloc(GMEM_MOVEABLE,(s.size()+1)*sizeof(wchar_t));
    if(!mem) return false;
    auto dst=static_cast<wchar_t*>(GlobalLock(mem));
    if(!dst) {GlobalFree(mem);return false;}
    std::copy(s.begin(),s.end(),dst); dst[s.size()]=0; GlobalUnlock(mem);
    bool ok=false;
    if(OpenClipboard(w)) {
        ok=EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,mem)!=nullptr;
        CloseClipboard();
    }
    if(!ok) GlobalFree(mem);
    return ok;
}
std::string pasteSetup() {
    HWND w=foregroundGame();
    if(!w || !OpenClipboard(w)) return {};
    auto mem=GetClipboardData(CF_UNICODETEXT);
    char buf[512]{};
    if(mem) {
        const auto n=std::min<size_t>(512,GlobalSize(mem)/sizeof(wchar_t));
        if(auto p=static_cast<const wchar_t*>(GlobalLock(mem))) {
            for(size_t i=0;i<n;i++) {
                if(!p[i]) { if(i<511) buf[i]=0; break; }
                if(i>=510 || i+1==n || p[i]>127) {buf[0]=0;break;}
                buf[i]=char(p[i]);
            }
            GlobalUnlock(mem);
        }
    }
    CloseClipboard();
    std::string s(buf);
    auto first=s.find_first_not_of(" \t\r\n");
    return first==std::string::npos?std::string():s.substr(first,s.find_last_not_of(" \t\r\n")-first+1);
}
template<class Read>
void setupAction(int action, Read readCode) {
    static std::string pending;
    static uint64_t expires=0;
    auto fields=setupFields();
    if(fields.empty()) {toast("Setup fields unavailable");return;}
    const auto now=GetTickCount64();
    if(action==kActCopySetup) {
        pending.clear();
        std::vector<int> values;
        for(auto i:fields) {
            int v=setupValue(*i);
            if(!setupValid(*i,v)) {toast("Setting outside sharing range");return;}
            values.push_back(v);
        }
        toast(copySetup(wb::dash::encode(values))?"Setup code copied":"Could not copy setup");
        return;
    }
    if(!std::isfinite(g_speedMs.load()) || std::abs(g_speedMs.load())>=.15 || g_hudBlocked.load()) {
        pending.clear();toast("Park before importing a setup");return;
    }
    const auto code=readCode();
    const bool apply=action==kActApplySetup && !pending.empty() && pending==code && now<expires;
    pending.clear();
    if(action==kActApplySetup && !apply) {toast("Read the code first, then apply within 30s");return;}
    const auto v=wb::dash::decode(code,fields.size());
    if(v.empty()) {toast("Invalid WB1 setup code");return;}
    int changed=0;
    for(size_t i=0;i<v.size();i++) {
        if(!setupValid(*fields[i],v[i])) {toast("Setup value out of range");return;}
        if(v[i]!=setupValue(*fields[i])) ++changed;
    }
    char msg[110]{};
    if(v[0]!=setupValue(*fields[0])) {
        std::snprintf(msg,sizeof(msg),"Select preset %ls first, then read again",kPresetNames[v[0]]);
        toast(msg);return;
    }
    if(!changed) { toast("Setup already matches");return; }
    if(!apply) {
        pending=code;expires=now+30000;
        std::snprintf(msg,sizeof(msg),"%ls: %d changes, gain %.2fx, HUD %d%%. Apply within 30s",kPresetNames[v[0]],changed,v[1]/100.,v[24]);
        toast(msg);return;
    }
    {
        std::lock_guard<std::mutex> lock(g_cfgLock);
        for(size_t j=1;j<v.size();j++) {
            auto& i=*fields[j];
            if(i.kind==ItemKind::Toggle) *i.flag=v[j]!=0;
            else *i.value=v[j]/(i.scale*std::pow(10.,i.decimals));
        }
    }
    g_menuDirty=true;
    toast("Setup applied. Undo restores menu-open values");
}
void setupAction(int action) { setupAction(action,pasteSetup); }
