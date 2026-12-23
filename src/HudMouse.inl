// The script fiber owns this UI. ViceHook samples client coordinates even
// when the game's camera pins the OS pointer. Never move the system cursor.
namespace mousehud {
using namespace wb::layout;
struct Mouse { uint32_t size; float x,y; BOOL inside; uint32_t buttons; int32_t wheel; };
static_assert(sizeof(Mouse)==24);
using Read=BOOL(*)(Mouse*);
Read& reader() {
    static auto fn=proc<Read>(GetModuleHandleW(L"ViceHook.dll"),"getMouseState");
    return fn;
}
Input input;
int slider=-1;
// The editor reads the mouse and moves the panel before the HUD is drawn
// (early), so the speedometer and its outline move in the same frame.
bool sampled=false;
Mouse early_m{sizeof(Mouse),0,0,FALSE,0,0};
bool canEdit(){
    return g_menuOpen && g_ui.ok && g_ui.block && reader() && g_guideStep<0 && !g_clutchOnly &&
        safe(g_speedMs.load(),g_hudBlocked.load(),g_phoneUp.load());
}
void ratios(double* r) {
    const double a=std::max(0.5f,windowAspect());
    r[Dial]=g_skin.width/std::max(1.f,g_skin.height)/a;
    for(int k=Inputs;k<=Tyres;k++) r[k]=1./a;
    r[Graph]=1.8/a;
    r[Radar]=1./a;
    r[Radio]=.419/.096/std::clamp(a,1.,4.);
}
// The panels the editor shows: the dial, and each telemetry block that is on.
void shownParts(bool* s) {
    const auto& c=g_cfg.tele;
    const bool coach=g_cfg.gear.driftMode==3, only=coach&&!c.enabled;
    s[0]=c.inputs&&!only; s[1]=c.gmeter&&!only; s[2]=c.drift||coach; s[3]=c.tyres&&!only; s[4]=c.graph&&!only; s[5]=c.radar&&carListOffered()&&!only;
}
bool shown(int i) {
    if(i==Dial) return true;
    if(i<Inputs||i>Radar) return false;
    bool s[kTeleParts]; shownParts(s);
    return s[i-Inputs];
}
bool joinedTele=false;   // JOIN pressed: save the blocks as one strip again
void border(Rect b,uint32_t col) {
    float d=.002f/windowAspect();
    g_ui.rect(b.x,b.y,b.w,.002f,col);g_ui.rect(b.x,b.y+b.h-.002f,b.w,.002f,col);
    g_ui.rect(b.x,b.y,d,b.h,col);g_ui.rect(b.x+b.w-d,b.y,d,b.h,col);
}
void reset(){input={};slider=-1;sampled=false;}
// Lay the telemetry blocks side by side again, from the first shown one.
void joinTele(){
    bool s[kTeleParts]; shownParts(s);
    int first=-1; for(int k=0;k<kTeleParts;k++) if(s[k]){first=k;break;}
    if(first<0) return;
    const Place o=g_edit.p[Inputs+first];
    const double a=std::max(0.5f,windowAspect());
    Place strip=o; strip.x=o.x; // the first block keeps its place
    for(int k=0;k<kTeleParts;k++) g_edit.p[Inputs+k]=stripPlace(strip,k,s,a);
    // stripPlace starts at block 0: shift so the first shown block stays put.
    const double shift=o.x-g_edit.p[Inputs+first].x;
    double r[kPanels]; ratios(r);
    for(int k=0;k<kTeleParts;k++){ g_edit.p[Inputs+k].x+=shift; fit(Inputs+k,g_edit.p[Inputs+k],r[Inputs+k]); }
    joinedTele=true;
}
}
void startLayout() {
    if(!mousehud::canEdit()) {toast("Park first. HUD editor needs ViceHook mouse support.");return;}
    auto& h=g_cfg.hud;auto& t=g_cfg.tele;
    wb::layout::Place all[wb::layout::kPanels]{};
    all[0]={h.x,h.y,h.size};
    bool s[wb::layout::kTeleParts]; mousehud::shownParts(s);
    const double a=std::max(0.5f,windowAspect());
    for(int k=0;k<wb::layout::kTeleParts;k++)
        all[wb::layout::Inputs+k]=t.part[k].x>=0?t.part[k]:wb::layout::stripPlace({t.x,t.y,t.size},k,s,a);
    g_edit.start(all,wb::layout::kPanels);
    double r[wb::layout::kPanels];mousehud::ratios(r);
    for(int i=0;i<=wb::layout::Radar;i++) wb::layout::fit(i,g_edit.p[i],r[i]);
    mousehud::reset();
    mousehud::joinedTele=false;
}
void finishLayout(bool save){
    if(!g_edit.active)return;
    save=save&&mousehud::canEdit();
    if(save) {
        auto* p=g_edit.p;
        double r[wb::layout::kPanels];mousehud::ratios(r);
        for(int i=0;i<=wb::layout::Radar;i++)wb::layout::snap(i,p[i],r[i]);
        auto round1=[](double x){return std::round(x*10)*.1;};
        bool s[wb::layout::kTeleParts]; mousehud::shownParts(s);
        {
            std::lock_guard<std::mutex> lock(g_cfgLock);
            auto& h=g_cfg.hud;auto& t=g_cfg.tele;
            h.x=std::round(p[0].x);h.y=std::round(p[0].y);h.size=std::round(p[0].size);
            int first=-1; for(int k=0;k<wb::layout::kTeleParts;k++) if(s[k]){first=k;break;}
            if(mousehud::joinedTele && first>=0) {
                // One strip again: its origin is where block 0 would sit.
                const auto& o=p[wb::layout::Inputs+first];
                const double a=std::max(0.5f,windowAspect());
                const auto zero=wb::layout::stripPlace({0,0,o.size},first,s,a);
                t.x=round1(std::max(0.0,o.x-zero.x));t.y=round1(o.y);t.size=std::round(o.size);
                for(auto& pt:t.part) pt={-1,0,0};
            } else for(int k=0;k<wb::layout::kTeleParts;k++) {
                if(!s[k]) continue;   // a hidden block keeps its place
                const auto& q=p[wb::layout::Inputs+k];
                t.part[k]={round1(q.x),round1(q.y),std::round(q.size)};
            }
        }
        saveMenu();rememberSaved();g_menuDirty=false;
    }
    g_edit.active=false;g_edit.drag=-1;mousehud::reset();
    toast(save?"HUD layout saved":"HUD layout cancelled");
}
namespace mousehud {
void clickKey(UINT vk){onKey(vk,0,0,FALSE,FALSE,FALSE,FALSE);}
void sliderAt(const MouseRow& row,float x){
    const auto& item=g_items[row.index];
    const double t=std::clamp((x-(row.box.x+row.box.w-.199f))/.1f,0.f,1.f);
    const double val=std::clamp(item.lo+item.step*std::round(t*(item.hi-item.lo)/item.step),item.lo,item.hi);
    std::lock_guard<std::mutex> lock(g_cfgLock);
    *item.value=val/item.scale;
    g_menuDirty=true;
}
void menu(const Mouse& m) {
    const Rect button{.58f,.018f,.19f,.04f},back{.78f,.018f,.19f,.04f};
    auto btn=[&](Rect b,const char* label) {
        themePanel(b.x,b.y,b.w,b.h,b.hit(m.x,m.y)?1.f:.85f);
        if(b.hit(m.x,m.y)) g_ui.rect(b.x,b.y+b.h-.003f,b.w,.003f,themeAccent());
        themeText(label,b.x+b.w/2,b.y+.010f,.018f,1,b.hit(m.x,m.y)?3:0);
        return (input.pressed&1) && b.hit(m.x,m.y);
    };
    const bool layout=btn(button,"EDIT HUD   [H]");
    const bool top=g_category<0&&g_group<0;
    const bool goBack=btn(back,top?"CLOSE":"BACK");
    if(layout){startLayout();return;}
    if(goBack || (input.pressed&2)) {slider=-1;clickKey(top?VK_ESCAPE:VK_BACK);return;}
    if(!(input.held&1))slider=-1;
    if(slider>=0) {
        for(auto& row:g_mouseRows)if(row.index==slider){sliderAt(row,m.x);return;}
        slider=-1;return;
    }
    for(const auto& row:g_mouseRows) {
        const Rect b=row.box;
        if(!b.hit(m.x,m.y))continue;
        const auto& it=g_items[row.index];
        if(it.kind==ItemKind::Sub||it.kind==ItemKind::Info)break;
        border(b,0x4CCDCB90);
        bool num=it.kind==ItemKind::Number;
        bool hud=it.section && (!wcscmp(it.section,L"HUD")||!wcscmp(it.section,L"Telemetry"));
        if(num && hud && input.steps && m.x>b.x+b.w*.53f) {
            g_menuSel=row.index;
            for(int i=0;i<std::abs(input.steps);i++)changeItem(input.steps>0?1:-1);
            return;
        }
        if(!(input.pressed&1))break;
        g_menuSel=row.index;
        if(num && hud && row.styled && !namedNumber(it) && it.step>0 &&
           m.x>=b.x+b.w-.202f && m.x<=b.x+b.w-.096f) {
            slider=row.index;sliderAt(row,m.x);return;
        }
        if(num) {
            // Keep non-HUD numeric controls keyboard-only to avoid accidental force changes.
            if(hud)changeItem(m.x<b.x+b.w*.78f?-1:1);
        } else clickKey(VK_RETURN);
        return;
    }
    for(int i=0;i<std::abs(input.steps);++i)moveSelection(input.steps>0?-1:1);
}
void layout(const Mouse& m) {
    double ratio[kPanels];ratios(ratio);
    int hover=-1;
    for(int i=0;i<=Radar;i++){
        if(!shown(i)) continue;
        const Rect b=box(i,g_edit.p[i],ratio[i]);
        if(b.hit(m.x,m.y)) hover=i;
        border(b,i==g_edit.selected?themeAccent():0xC0CBDAB0);
    }
    const Rect toolbar{.08f,.012f,.84f,.057f};
    themePanel(toolbar.x,toolbar.y,toolbar.w,toolbar.h,.97f);
    themeText("Drag to move  /  Scroll to resize",.094f,.031f,.016f,0,1);
    auto button=[&](float x,float w,const char* label,bool active) {
        Rect b{x,.021f,w,.039f};
        const bool over=b.hit(m.x,m.y);
        g_ui.rect(x,b.y,w,b.h,over?themeAccent():active?themeDimFill():themeTrack());
        themeText(label,x+w/2,.032f,.015f,1,over||active?0:1);
        return (input.pressed&1) && over;
    };
    if(input.pressed&2){finishLayout(false);return;}
    const char* labels[]={"DIAL","PEDALS","G","DRIFT","TYRES","GRAPH","RADAR"};
    float bx=.30f;
    for(int i=0;i<=Radar;i++) {
        if(!shown(i)) continue;
        if(button(bx,.055f,labels[i],g_edit.selected==i))g_edit.selected=i;
        bx+=.058f;
    }
    if(button(.712f,.058f,"JOIN",joinedTele)){joinTele();return;}
    if(button(.774f,.058f,"SAVE",true)){finishLayout(true);return;}
    if(button(.836f,.076f,"CANCEL",false)){finishLayout(false);return;}
    if(!shown(g_edit.selected)) g_edit.selected=Dial;
    int selected=g_edit.selected;
    const Rect b=box(selected,g_edit.p[selected],ratio[selected]);
    if(b.hit(m.x,m.y))hover=selected;
    if(toolbar.hit(m.x,m.y)&&g_edit.drag<0)return;
    if(hover>=0)border(box(hover,g_edit.p[hover],ratio[hover]),0xFFFFFFFF);
    if(!sampled)g_edit.move(hover,m.x,m.y,input,ratio);
    if(g_edit.drag>=Inputs || (hover>=Inputs && input.steps)) joinedTele=false;   // moved apart again
}
// Before drawHud: read the mouse once and move the dragged panel, so the
// HUD drawn this frame is already where the pointer is.
void early() {
    sampled=false;
    if(!g_edit.active || !canEdit() || g_learning>=0 || g_keyLearning || g_clutchOnly || onPedalPage()) return;
    Mouse m{sizeof(Mouse),0,0,FALSE,0,0};
    if(!reader()(&m) || !m.inside || !std::isfinite(m.x) || !std::isfinite(m.y)) return;
    input.sample(m.buttons,m.wheel);
    double ratio[kPanels];ratios(ratio);
    int hover=-1;
    for(int i=0;i<=Radar;i++) if(shown(i) && box(i,g_edit.p[i],ratio[i]).hit(m.x,m.y)) hover=i;
    if(box(g_edit.selected,g_edit.p[g_edit.selected],ratio[g_edit.selected]).hit(m.x,m.y)) hover=g_edit.selected;
    const Rect toolbar{.08f,.012f,.84f,.057f};
    if(!(toolbar.hit(m.x,m.y)&&g_edit.drag<0)) g_edit.move(hover,m.x,m.y,input,ratio);
    if(g_edit.drag>=Inputs || (hover>=Inputs && input.steps)) joinedTele=false;
    early_m=m;sampled=true;
}
void frame() {
    if(!canEdit() || g_learning>=0 || g_keyLearning || g_clutchOnly || onPedalPage()) {reset();return;}
    static auto top=proc<int(*)(char*,int)>(GetModuleHandleW(L"ViceHook.dll"),"inputOwnerTop");
    char owner[128]{};
    if(top && top(owner,sizeof owner)>0){if(g_edit.active)finishLayout(false);reset();return;}
    Mouse m{sizeof(Mouse),0,0,FALSE,0,0};
    if(sampled) m=early_m;
    else if(!reader()(&m)) {if(g_edit.active)finishLayout(false);reset();return;}
    g_ui.block(kBlockKeyboard|kBlockPadNav|4u|8u);
    if(!m.inside || !std::isfinite(m.x) || !std::isfinite(m.y)) {reset();g_edit.drag=-1;return;}
    if(!sampled) input.sample(m.buttons,m.wheel);
    if(g_edit.active)layout(m); else menu(m);
    const float d=.002f/windowAspect();
    g_ui.rect(m.x-d,m.y-.002f,4*d,.025f,0x091322FF);
    g_ui.rect(m.x-d,m.y-.002f,12*d,.008f,0x091322FF);
    g_ui.rect(m.x,m.y,2*d,.021f,0x62FFDDFF);
    g_ui.rect(m.x,m.y,10*d,.004f,0x62FFDDFF);
    sampled=false;
}
}
