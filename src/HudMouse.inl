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
    const auto& c=g_cfg.tele;
    const bool coach=g_cfg.gear.driftMode==3;
    int count=c.inputs+c.gmeter+c.tyres+(c.drift||coach);
    int width=count*104+(c.graph?180:-4);
    if(coach&&!c.enabled) width=100;
    r[0]=g_skin.width/std::max(1.f,g_skin.height)/a;
    r[1]=std::max(width,100)/100./a;
    r[2]=.419/.096/std::clamp(a,1.,4.);
}
void border(Rect b,uint32_t col) {
    float d=.002f/windowAspect();
    g_ui.rect(b.x,b.y,b.w,.002f,col);g_ui.rect(b.x,b.y+b.h-.002f,b.w,.002f,col);
    g_ui.rect(b.x,b.y,d,b.h,col);g_ui.rect(b.x+b.w-d,b.y,d,b.h,col);
}
void reset(){input={};slider=-1;sampled=false;}
}
void startLayout() {
    if(!mousehud::canEdit()) {toast("Park first. HUD editor needs ViceHook mouse support.");return;}
    auto& h=g_cfg.hud;auto& t=g_cfg.tele;
    g_edit.start({h.x,h.y,h.size},{t.x,t.y,t.size},{});
    double r[3];mousehud::ratios(r);
    for(int i=0;i<2;i++) wb::layout::fit(i,g_edit.p[i],r[i]);
    mousehud::reset();
}
void finishLayout(bool save){
    if(!g_edit.active)return;
    save=save&&mousehud::canEdit();
    if(save) {
        auto* p=g_edit.p;
        double r[3];mousehud::ratios(r);
        for(int i=0;i<2;i++)wb::layout::snap(i,p[i],r[i]);
        auto round1=[](double x){return std::round(x*10)*.1;};
        {
            std::lock_guard<std::mutex> lock(g_cfgLock);
            auto& h=g_cfg.hud;auto& t=g_cfg.tele;
            h.x=std::round(p[0].x);h.y=std::round(p[0].y);h.size=std::round(p[0].size);
            t.x=round1(p[1].x);t.y=round1(p[1].y);t.size=std::round(p[1].size);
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
        g_ui.rect(b.x,b.y,b.w,b.h,b.hit(m.x,m.y)?0x127C79FF:0x101B29F5);
        g_ui.text(label,b.x+b.w/2,b.y+.009f,.019f,0xE1FFFAFF,1);
        return (input.pressed&1) && b.hit(m.x,m.y);
    };
    const bool layout=btn(button,"EDIT HUD   [H]");
    const bool goBack=btn(back,g_category<0?"CLOSE":"BACK");
    if(layout){startLayout();return;}
    if(goBack || (input.pressed&2)) {slider=-1;clickKey(g_category<0?VK_ESCAPE:VK_BACK);return;}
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
    double ratio[3];ratios(ratio);
    int hover=-1;
    for(int i=0;i<2;i++){
        const Rect b=box(i,g_edit.p[i],ratio[i]);
        if(b.hit(m.x,m.y)) hover=i;
        border(b,i==g_edit.selected?0x4BF8DFFF:0xC0CBDAB0);
    }
    const Rect toolbar{.18f,.012f,.64f,.057f};
    g_ui.rect(toolbar.x,toolbar.y,toolbar.w,toolbar.h,0x0F1628F8);
    g_ui.text("Drag to move   /   Scroll to resize",.194f,.029f,.018f,0xF5FFFFFF,0);
    auto button=[&](float x,float w,const char* label,bool active) {
        Rect b{x,.021f,w,.039f};
        g_ui.rect(x,b.y,w,b.h,b.hit(m.x,m.y)?0x097D77FF:active?0x16595CFF:0x2A354CFF);
        g_ui.text(label,x+w/2,.031f,.016f,0xFFFFFFFF,1);
        return (input.pressed&1) && b.hit(m.x,m.y);
    };
    if(input.pressed&2){finishLayout(false);return;}
    const char* labels[]={"DIAL","TELE"};
    for(int i=0;i<2;i++) if(button(.522f+i*.067f,.062f,labels[i],g_edit.selected==i))g_edit.selected=i;
    if(button(.665f,.062f,"SAVE",true)){finishLayout(true);return;}
    if(button(.732f,.079f,"CANCEL",false)){finishLayout(false);return;}
    int selected=g_edit.selected;
    const Rect b=box(selected,g_edit.p[selected],ratio[selected]);
    if(b.hit(m.x,m.y))hover=selected;
    if(toolbar.hit(m.x,m.y)&&g_edit.drag<0)return;
    if(hover>=0)border(box(hover,g_edit.p[hover],ratio[hover]),0xFFFFFFFF);
    if(!sampled)g_edit.move(hover,m.x,m.y,input,ratio);
}
// Before drawHud: read the mouse once and move the dragged panel, so the
// HUD drawn this frame is already where the pointer is.
void early() {
    sampled=false;
    if(!g_edit.active || !canEdit() || g_learning>=0 || g_keyLearning || g_clutchOnly || onPedalPage()) return;
    Mouse m{sizeof(Mouse),0,0,FALSE,0,0};
    if(!reader()(&m) || !m.inside || !std::isfinite(m.x) || !std::isfinite(m.y)) return;
    input.sample(m.buttons,m.wheel);
    double ratio[3];ratios(ratio);
    int hover=-1;
    for(int i=0;i<2;i++) if(box(i,g_edit.p[i],ratio[i]).hit(m.x,m.y)) hover=i;
    if(box(g_edit.selected,g_edit.p[g_edit.selected],ratio[g_edit.selected]).hit(m.x,m.y)) hover=g_edit.selected;
    const Rect toolbar{.18f,.012f,.64f,.057f};
    if(!(toolbar.hit(m.x,m.y)&&g_edit.drag<0)) g_edit.move(hover,m.x,m.y,input,ratio);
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
