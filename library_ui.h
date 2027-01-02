#include <propkey.h>
#include <mfreadwrite.h>
#include <list>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <uxtheme.h>
#pragma comment(lib,"mfreadwrite.lib")

// Native library resources exist only while this window is open.
HWND libraryWindow = nullptr, libraryList = nullptr;
bool settingsPage = false;
std::vector<fs::path> libraryFiles;
HFONT uiFont = nullptr;
HBRUSH uiBrush = nullptr;
ULONG_PTR graphicsToken = 0;
std::unique_ptr<Gdiplus::Bitmap> previewImage;
std::wstring statsText = L"Measuring...";
double lastCPU = 0;
ULONGLONG lastSample = 0;
float previewOpacity = 1;
// Switching videos cross-fades the scaled previews: the old one stays underneath while the new one fades in.
float switchFade = 1, switchProgress = 1;
std::chrono::steady_clock::time_point switchStart;
struct ScaledPreview{HBITMAP bitmap=nullptr;const void *of=nullptr;int wide=0,tall=0;} previewScaled,previewFrom,quickPreview;
void dropScaled(ScaledPreview &p){if(p.bitmap)DeleteObject(p.bitmap);p=ScaledPreview{};}
// True while the Library panel is moving: images are scaled quickly and tiles stretched instead of redrawn.
#pragma comment(lib,"winmm.lib")
#pragma comment(lib,"msimg32.lib")
bool fastDraw = false;
float barFade = 1;
// While the panel moves, paints reuse one image each instead of allocating a full-window image per frame.
struct Canvas { HBITMAP bitmap = nullptr; int wide = 0, tall = 0; };
Canvas canvases[2];
bool settingsMoving=false;
HBITMAP canvasFor(int slot, HDC reference, int wide, int tall, bool &owned) {
  owned = !fastDraw && !settingsMoving;
  if (owned)
    return CreateCompatibleBitmap(reference, wide, tall);
  auto &c = canvases[slot];
  if (!c.bitmap || c.wide < wide || c.tall < tall) {
    if (c.bitmap)
      DeleteObject(c.bitmap);
    c = {CreateCompatibleBitmap(reference, std::max(wide, c.wide), std::max(tall, c.tall)), std::max(wide, c.wide), std::max(tall, c.tall)};
  }
  return c.bitmap;
}
void releaseCanvases() {
  dropScaled(quickPreview);
  for (auto &c : canvases) {
    if (c.bitmap)
      DeleteObject(c.bitmap);
    c = {};
  }
}
COLORREF mixColor(COLORREF from, COLORREF to, double t) {
  t = std::clamp(t, 0., 1.);
  return RGB(GetRValue(from) + (GetRValue(to) - GetRValue(from)) * t, GetGValue(from) + (GetGValue(to) - GetGValue(from)) * t,
             GetBValue(from) + (GetBValue(to) - GetBValue(from)) * t);
}
int libraryDpi = 96;
int px(int v){return MulDiv(v,libraryDpi,96);}
int dip(int v){return MulDiv(v,96,libraryDpi);}
RECT units(RECT r){return {dip(r.left),dip(r.top),dip(r.right),dip(r.bottom)};}
struct UiDC {
  HDC dc; int saved;
  UiDC(HDC h):dc(h),saved(SaveDC(h)){
    SetMapMode(h,MM_ANISOTROPIC);
    SetWindowExtEx(h,96,96,nullptr);SetViewportExtEx(h,libraryDpi,libraryDpi,nullptr);
  }
  ~UiDC(){RestoreDC(dc,saved);}
};
constexpr COLORREF cWindow=RGB(25,27,37),cSidebar=RGB(23,25,35),cRaised=RGB(38,40,54),
  cHover=RGB(42,43,57),cLine=RGB(52,53,65),cInk=RGB(36,27,53),
  cText=RGB(245,243,250),cSoft=RGB(217,215,225),cMuted=RGB(172,174,191),cDisabled=RGB(121,115,134),
  cEdge=RGB(98,99,116),cSmall=RGB(196,198,212);
// The accent and everything tinted by it; setAccent derives the family from one light color.
constexpr COLORREF defaultAccent=RGB(215,196,255);
COLORREF cAccent,cAccentHot,cAccentDown,cAccentOff,cAccentPress,cSelected,cSelectedLine;
void setAccent(COLORREF a){
  cAccent=a;
  cAccentHot=mixColor(a,RGB(255,255,255),.3);
  cAccentDown=mixColor(a,RGB(0,0,0),.1);
  cAccentOff=mixColor(cWindow,a,.25);
  cAccentPress=mixColor(cWindow,a,.17);
  cSelected=mixColor(cWindow,a,.12);
  cSelectedLine=mixColor(cWindow,a,.3);
}
const bool accentReady=(setAccent(defaultAccent),true);
constexpr COLORREF accentPresets[8]={RGB(215,196,255),RGB(169,199,255),RGB(143,224,214),RGB(174,227,162),
                                     RGB(246,211,138),RGB(255,181,156),RGB(255,177,193),RGB(245,179,236)};
int accentMode=0;
RECT swatchRect(int k);
COLORREF accentPick=defaultAccent,accentCustom=CLR_INVALID;
int swatchHot=-1,swatchDown=-1;
// The cover slider's value while it is dragged; 0 when it isn't.
int coverDrag=0;
int swatchAt(POINT at){
  for(int k=0;k<11;k++){
    if(k==8 && accentCustom==CLR_INVALID)continue;
    RECT box=swatchRect(k);InflateRect(&box,3,3);
    if(PtInRect(&box,at))return k;
  }
  return -1;
}
COLORREF hlsColor(double hue,double light,double saturation);
// The accent fills buttons under dark text, so a custom color is lightened, keeping its hue, until that text stays readable.
COLORREF readableAccent(COLORREF c){
  auto linear=[](int v){double s=v/255.;return s<=.04045?s/12.92:std::pow((s+.055)/1.055,2.4);};
  auto luminance=[&](COLORREF k){return .2126*linear(GetRValue(k))+.7152*linear(GetGValue(k))+.0722*linear(GetBValue(k));};
  if(luminance(c)>=.45)return c;
  double r=GetRValue(c)/255.,g=GetGValue(c)/255.,b=GetBValue(c)/255.;
  double high=std::max({r,g,b}),low=std::min({r,g,b}),chroma=high-low,light=(high+low)/2,hue=0;
  double saturation=chroma>0?chroma/(1-std::fabs(2*light-1)):0;
  if(chroma>0)hue=(high==r?std::fmod((g-b)/chroma+6,6.):high==g?(b-r)/chroma+2:(r-g)/chroma+4)/6;
  for(;light<.97;light+=.01){c=hlsColor(hue,light,saturation);if(luminance(c)>=.45)break;}
  return c;
}
// The accent choice before the custom panel or eyedropper opened, restored if they are cancelled.
struct AccentChoice{int mode;COLORREF pick;} accentBefore{};
int colorAction=0;
bool customChosen();
void openColorPanel(COLORREF start);
void startEyedropper();
bool previewingAccent();
bool fontExists(const wchar_t *family){
  HDC dc=GetDC(nullptr);LOGFONT query{};query.lfCharSet=DEFAULT_CHARSET;wcscpy_s(query.lfFaceName,family);
  bool found=false;
  EnumFontFamiliesEx(dc,&query,[](const LOGFONT*,const TEXTMETRIC*,DWORD,LPARAM out){*(bool*)out=true;return 0;},(LPARAM)&found,0);
  ReleaseDC(nullptr,dc);return found;
}
const wchar_t *textFace(){static auto face=fontExists(L"Segoe UI Variable Text")?L"Segoe UI Variable Text":L"Segoe UI";return face;}
const wchar_t *displayFace(){static auto face=fontExists(L"Segoe UI Variable Display")?L"Segoe UI Variable Display":L"Segoe UI";return face;}
const wchar_t *iconFace(){static auto face=fontExists(L"Segoe Fluent Icons")?L"Segoe Fluent Icons":L"Segoe MDL2 Assets";return face;}
struct DpiScope{int old;DpiScope(int dpi):old(libraryDpi){libraryDpi=dpi;}~DpiScope(){libraryDpi=old;}};
// GDI+ drawing in device pixels with anti-aliasing; callers pass 96-dpi layout units.
struct DeviceDC{HDC dc;int saved;DeviceDC(HDC h):dc(h),saved(SaveDC(h)){SetMapMode(h,MM_TEXT);}~DeviceDC(){RestoreDC(dc,saved);}};
struct Smooth:DeviceDC{
  Gdiplus::Graphics g;
  Smooth(HDC h):DeviceDC(h),g(h){g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);}
};
float fpx(float v){return v*libraryDpi/96.f;}
Gdiplus::RectF frect(RECT r){return {fpx((float)r.left),fpx((float)r.top),fpx((float)(r.right-r.left)),fpx((float)(r.bottom-r.top))};}
Gdiplus::Color gdip(COLORREF c,BYTE alpha=255){return Gdiplus::Color(alpha,GetRValue(c),GetGValue(c),GetBValue(c));}
void roundPath(Gdiplus::GraphicsPath &path,Gdiplus::RectF r,float radius){
  float d=std::min({radius*2,r.Width,r.Height});
  path.AddArc(r.X,r.Y,d,d,180,90);path.AddArc(r.GetRight()-d,r.Y,d,d,270,90);
  path.AddArc(r.GetRight()-d,r.GetBottom()-d,d,d,0,90);path.AddArc(r.X,r.GetBottom()-d,d,d,90,90);
  path.CloseFigure();
}
void fillRound(HDC dc,RECT r,COLORREF color,float radius,BYTE alpha=255){
  Smooth s(dc);Gdiplus::GraphicsPath path;roundPath(path,frect(r),fpx(radius));
  Gdiplus::SolidBrush brush(gdip(color,alpha));s.g.FillPath(&brush,&path);
}
void strokeRound(HDC dc,RECT r,COLORREF color,float radius,float thickness,BYTE alpha=255){
  Smooth s(dc);auto box=frect(r);float w=fpx(thickness);box.Inflate(-w/2,-w/2);
  Gdiplus::GraphicsPath path;roundPath(path,box,fpx(radius)-w/2);
  Gdiplus::Pen pen(gdip(color,alpha),w);s.g.DrawPath(&pen,&path);
}
// Paints the background color outside a rounded rectangle so image corners are anti-aliased.
void roundCorners(HDC dc,RECT r,float radius,COLORREF background){
  Smooth s(dc);auto box=frect(r);Gdiplus::GraphicsPath path(Gdiplus::FillModeAlternate);
  path.AddRectangle(box);roundPath(path,box,fpx(radius));
  Gdiplus::SolidBrush brush(gdip(background));s.g.FillPath(&brush,&path);
}
void drawCover(HDC dc,Gdiplus::Image *image,RECT r,float opacity=1){
  Smooth s(dc);auto box=frect(r);
  float iw=(float)image->GetWidth(),ih=(float)image->GetHeight();
  float scale=std::max(box.Width/iw,box.Height/ih),sw=box.Width/scale,sh=box.Height/scale;
  if(fastDraw)s.g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
  Gdiplus::ColorMatrix matrix={1,0,0,0,0,0,1,0,0,0,0,0,1,0,0,0,0,0,opacity,0,0,0,0,0,1};
  Gdiplus::ImageAttributes attributes;
  if(opacity<.999f)attributes.SetColorMatrix(&matrix);
  attributes.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
  s.g.DrawImage(image,box,(iw-sw)/2,(ih-sh)/2,sw,sh,Gdiplus::UnitPixel,&attributes);
}
// Fonts are kept while the Library is open: recreating one each call made Windows rasterize every glyph on every frame.
std::map<std::tuple<int,int,std::wstring>,HFONT> fontCache;
HBITMAP shadeColumn=nullptr;int shadeTall=0;
void freeDrawingCaches(){
  for(auto &entry:fontCache)DeleteObject(entry.second);
  fontCache.clear();
  if(shadeColumn)DeleteObject(shadeColumn);
  shadeColumn=nullptr;shadeTall=0;
}
// GDI fakes semibold by thickening Regular; the real Semibold face is a family of its own.
std::wstring weightedFace(const wchar_t *family,int weight){
  std::wstring face=family,semibold=(face+L" Semibold").substr(0,LF_FACESIZE-1);
  return weight==FW_SEMIBOLD && fontExists(semibold.c_str())?semibold:face;
}
HFONT cachedFont(int size,int weight,const wchar_t *family){
  HFONT &font=fontCache[{px(size),weight,family}];
  if(!font)font=CreateFont(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,weightedFace(family,weight).c_str());
  return font;
}
// Height above the baseline of a capital and of a lowercase x in the selected font.
std::pair<int,int> letterHeights(HDC dc){
  MAT2 identity{{0,1},{0,0},{0,0},{0,1}};
  GLYPHMETRICS cap{},low{};
  GetGlyphOutline(dc,L'H',GGO_METRICS,&cap,0,nullptr,&identity);GetGlyphOutline(dc,L'x',GGO_METRICS,&low,0,nullptr,&identity);
  return {cap.gmptGlyphOrigin.y,low.gmptGlyphOrigin.y};
}
float letterMiddle(HDC dc){auto [cap,low]=letterHeights(dc);return (cap+low)/4.f;}
// Centers capitals in the box. Plain vertical centering centers the font's line box, whose tall ascent leaves more room above.
int opticalBaseline(HDC dc,int top,int bottom){return (int)lroundf((top+bottom)/2.f+letterHeights(dc).first/2.f);}
int paintText(HDC dc, const std::wstring &text, RECT rect, int size,
               COLORREF color, int weight=FW_NORMAL, UINT flags=DT_LEFT|DT_TOP|DT_SINGLELINE,
               const wchar_t *family=nullptr, bool optical=false) {
  // Measure and rasterize in device pixels so fractional DPI doesn't round glyph advances in layout units.
  DeviceDC deviceDc(dc);
  rect={px(rect.left),px(rect.top),px(rect.right),px(rect.bottom)};
  if(!family)family=size>=24?displayFace():textFace();
  auto old = SelectObject(dc, cachedFont(size,weight,family));
  if(optical && (flags&DT_VCENTER) && !(flags&DT_CALCRECT)){
    TEXTMETRIC metrics{};GetTextMetrics(dc,&metrics);
    rect.top=opticalBaseline(dc,rect.top,rect.bottom)-metrics.tmAscent;rect.bottom=rect.top+metrics.tmHeight;
    flags=(flags&~DT_VCENTER)|DT_TOP;
  }
  SetTextColor(dc, color);
  SetBkMode(dc, TRANSPARENT);
  SIZE extent{};GetTextExtentPoint32(dc,text.c_str(),(int)text.size(),&extent);
  DrawText(dc,text.c_str(),-1,&rect,flags|DT_END_ELLIPSIS|DT_NOPREFIX);
  SelectObject(dc, old);
  return dip(extent.cx);
}
// The preview's bottom shade: one column, made once per height and stretched across, instead of a GDI+ gradient per frame.
void shadePreview(HDC dc,RECT box){
  int top=px(box.top),tall=px(box.bottom)-top;
  if(tall<=0)return;
  if(!shadeColumn || shadeTall!=tall){
    if(shadeColumn)DeleteObject(shadeColumn);
    BITMAPINFO info{{sizeof(BITMAPINFOHEADER),1,-tall,1,32,BI_RGB}};
    void *bits=nullptr;
    shadeColumn=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!shadeColumn)return;
    shadeTall=tall;
    auto pixel=static_cast<UINT32*>(bits);
    for(int y=0;y<tall;y++){
      UINT32 a=225*(y+1)/(tall+2);
      pixel[y]=a<<24|(16*a/255)|(9*a/255)<<8|(8*a/255)<<16;
    }
  }
  HDC image=CreateCompatibleDC(dc);auto before=SelectObject(image,shadeColumn);
  DeviceDC devicePixels(dc);
  GdiAlphaBlend(dc,px(box.left),top,px(box.right)-px(box.left),tall,image,0,0,1,tall,{AC_SRC_OVER,0,255,AC_SRC_ALPHA});
  SelectObject(image,before);DeleteDC(image);
}
void paintIcon(HDC dc,const wchar_t *glyph,RECT box,int size,COLORREF color){
  paintText(dc,glyph,box,size,color,FW_NORMAL,DT_CENTER|DT_VCENTER|DT_SINGLELINE,iconFace());
}
// Centers the icon's ink on the middle of the lettering paintText draws in textBox (vertically centered unless textTop).
enum TextAlign{TextCentered,TextTop,TextOptical};
void paintIcon(HDC dc,const wchar_t *glyph,RECT box,int size,COLORREF color,RECT textBox,int textSize,int textWeight=FW_NORMAL,TextAlign align=TextCentered){
  DeviceDC deviceDc(dc);
  MAT2 identity{{0,1},{0,0},{0,0},{0,1}};
  auto metrics=[&](wchar_t c){GLYPHMETRICS g{};GetGlyphOutline(dc,c,GGO_METRICS,&g,0,nullptr,&identity);return g;};
  auto old=SelectObject(dc,cachedFont(textSize,textWeight,textSize>=24?displayFace():textFace()));
  TEXTMETRIC text{};GetTextMetrics(dc,&text);
  int top=px(textBox.top),baseline=align==TextOptical?opticalBaseline(dc,top,px(textBox.bottom)):
                                     top+(align==TextTop?0:(px(textBox.bottom)-top-text.tmHeight)/2)+text.tmAscent;
  float middle=align==TextOptical?(top+px(textBox.bottom))/2.f:baseline-letterMiddle(dc);
  SelectObject(dc,cachedFont(size,FW_NORMAL,iconFace()));
  TEXTMETRIC iconMetrics{};GetTextMetrics(dc,&iconMetrics);
  auto ink=metrics(glyph[0]);
  int cell=(int)lroundf(middle-(iconMetrics.tmAscent-ink.gmptGlyphOrigin.y+ink.gmBlackBoxY/2.f));
  RECT r{px(box.left),cell,px(box.right),cell+iconMetrics.tmHeight};
  SetTextColor(dc,color);SetBkMode(dc,TRANSPARENT);
  DrawText(dc,glyph,-1,&r,DT_CENTER|DT_TOP|DT_SINGLELINE|DT_NOPREFIX);
  SelectObject(dc,old);
}
void focusRing(HDC dc,RECT r,float radius){strokeRound(dc,r,RGB(255,255,255),radius,2);}
std::vector<std::unique_ptr<Gdiplus::Bitmap>> rowImages;
RECT titleBox{};
bool titleHot=false;
std::wstring cpuValue=L"—",ramValue=L"—",gpuValue=L"—";
int hoveredRow = -1, selectedRow = -1;
// The Library panel's width in layout units; it can be dragged wider or fill the window.
int sideWidth = 236, sideLast = 236;
bool sideFull = false, mainOff = false;
// The Library filled the window because the preview stopped fitting, not because the user chose it.
bool autoFull = false;
bool gridMode() { return sideWidth >= 400; }
int heroBottom(int widthDip, int heightDip) {
  return std::min(heightDip - 222, 92 + MulDiv(widthDip - sideWidth - 56, 100, 197));
}
std::vector<std::wstring> videoDetails;
std::wstring cleanName(std::wstring name){
  for(auto &c:name)if(c==L'-'||c==L'_'||c==L'.')c=L' ';
  static const std::wregex tag(LR"(\d{3,4}p|\d{3,5}x\d{3,5}|\d{2,3}fps|original|[48]k|u?hd|fhd)",std::regex::icase);
  static const std::wregex glued(LR"((.*[a-z])([48]k|u?hd|fhd))",std::regex::icase);
  static const std::set<std::wstring> minor{L"a",L"an",L"and",L"at",L"by",L"for",L"in",L"of",L"on",L"the",L"to"};
  std::wistringstream words(name);std::wstring word,out;
  while(words>>word){
    if(std::regex_match(word,tag))continue;
    std::wsmatch parts;if(std::regex_match(word,parts,glued))word=parts[1];
    bool lower=std::none_of(word.begin(),word.end(),[](wchar_t c){return iswupper(c)!=0;});
    if(lower && (out.empty() || !minor.count(word)))word[0]=towupper(word[0]);
    out+=(out.empty()?L"":L" ")+word;
  }
  return out.empty()?name:out;
}
std::wstring readVideoDetails(const fs::path &path,DWORD *widthOut=nullptr,DWORD *heightOut=nullptr,DWORD *rateOut=nullptr,ULONGLONG *durationOut=nullptr) {
  ComPtr<IPropertyStore> properties;
  std::wstring details;
  DWORD frameWidth = 0, frameHeight = 0, rate = 0;
  ULONGLONG duration = 0;
  if (SUCCEEDED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT,
                                                  IID_PPV_ARGS(&properties)))) {
    auto number = [&](REFPROPERTYKEY key) {
      PROPVARIANT value{};
      DWORD result = 0;
      if (SUCCEEDED(properties->GetValue(key, &value)) && value.vt == VT_UI4)
        result = value.ulVal;
      PropVariantClear(&value);
      return result;
    };
    frameWidth = number(PKEY_Video_FrameWidth);
    frameHeight = number(PKEY_Video_FrameHeight);
    rate = number(PKEY_Video_FrameRate);
    PROPVARIANT value{};
    if(SUCCEEDED(properties->GetValue(PKEY_Media_Duration,&value)) && value.vt==VT_UI8)duration=value.uhVal.QuadPart;
    PropVariantClear(&value);
  }
  // Windows' file properties miss some formats, such as GIF and WebM.
  if (!frameWidth || !frameHeight || !rate) {
    DWORD w = 0, h = 0, r = 0;
    ULONGLONG d = 0;
    if (videoFacts(path, w, h, r, d)) {
      if (!frameWidth || !frameHeight) frameWidth = w, frameHeight = h;
      if (!rate) rate = r;
      if (!duration) duration = d;
    }
  }
  if(widthOut)*widthOut=frameWidth;
  if(heightOut)*heightOut=frameHeight;
  if(rateOut)*rateOut=rate;
  if(durationOut)*durationOut=duration;
  if (frameHeight) details = std::to_wstring(frameHeight) + L"p";
  if (rate) {
    wchar_t fps[32];
    swprintf_s(fps, rate % 1000 ? L"%.2f" : L"%.0f", rate / 1000.);
    details += (details.empty()?L"":L" · ") + std::wstring(fps) + L" fps";
  }
  return details.empty()?L"Video":details;
}
// Reading a video's properties opens the file, so the result is kept with the file's write time.
fs::path detailsFile(){
  auto file=folder/L"library-details.ini";
  std::error_code ignored;
  if(!fs::exists(file,ignored)){std::ofstream ini(file,std::ios::binary);ini.write("\xff\xfe",2);}
  return file;
}
std::wstring cachedDetails(const fs::path &video){
  std::error_code missing;
  auto stamp=std::to_wstring(fs::last_write_time(video,missing).time_since_epoch().count());
  if(missing)return readVideoDetails(video);
  auto key=posterPath(video).stem().wstring(),file=detailsFile().wstring();
  wchar_t saved[256]{};
  GetPrivateProfileString(L"details",key.c_str(),L"",saved,256,file.c_str());
  std::wstring value=saved;
  auto bar=value.find(L'|');
  if(bar!=std::wstring::npos && !value.compare(0,bar,stamp))return value.substr(bar+1);
  auto details=readVideoDetails(video);
  WritePrivateProfileString(L"details",key.c_str(),(stamp+L"|"+details).c_str(),file.c_str());
  return details;
}
bool isPlaybackCopy(const fs::path &video){
  auto copies=(folder/L"optimized").wstring()+L"\\";
  return !_wcsnicmp(video.c_str(),copies.c_str(),copies.size());
}
void menu(const POINT *anchor=nullptr);
// Without a byte-order mark, Windows saves names in the ANSI code page, which can't hold every name.
// An older file in that form is rewritten once as UTF-16, decoded with the code page it was written in.
fs::path namesFile(){
  auto file=folder/L"library-names.ini";
  static bool unicode=false;
  if(unicode)return file;
  std::ifstream in(file,std::ios::binary);
  std::string bytes((std::istreambuf_iterator<char>(in)),{});
  in.close();
  if(bytes.size()>=2 && BYTE(bytes[0])==0xFF && BYTE(bytes[1])==0xFE)return unicode=true,file;
  std::wstring text(MultiByteToWideChar(CP_ACP,0,bytes.data(),int(bytes.size()),nullptr,0),L'\0');
  MultiByteToWideChar(CP_ACP,0,bytes.data(),int(bytes.size()),text.data(),int(text.size()));
  auto temp=file;temp+=L".tmp";
  std::ofstream out(temp,std::ios::binary);
  out.write("\xff\xfe",2);
  out.write(reinterpret_cast<const char*>(text.data()),text.size()*sizeof(wchar_t));
  out.close();
  unicode=out && MoveFileEx(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING);
  return file;
}
// Names are read from disk once, not on every frame; saving a name clears this.
std::map<std::wstring,std::wstring> nameCache;
std::wstring displayName(const fs::path &p){
  auto known=nameCache.find(p.wstring());
  if(known!=nameCache.end())return known->second;
  wchar_t custom[256]{};
  auto key=posterPath(p).stem().wstring();
  GetPrivateProfileString(L"names",key.c_str(),L"",custom,256,namesFile().c_str());
  return nameCache[p.wstring()]=*custom?std::wstring(custom):cleanName(p.stem().wstring());
}
fs::path thumbnailPath(const fs::path &video){
  auto path=posterPath(video);
  path.replace_extension(L".preview.bmp");
  return path;
}
fs::path artworkPath(const fs::path &video){
  auto thumbnail=thumbnailPath(video);
  return fs::exists(thumbnail)?thumbnail:posterPath(video);
}
void panel(HDC dc,RECT r,COLORREF color){
  HBRUSH b=CreateSolidBrush(color);FillRect(dc,&r,b);DeleteObject(b);
}
void fillRect(HDC dc,RECT r,COLORREF color){UiDC mapping(dc);panel(dc,r,color);}

void updateBattery() {
  SYSTEM_POWER_STATUS power{};
  // Before Windows 11 24H2 only battery saver existed, and it ran only on battery.
  bool saver = energySaver >= 0 ? energySaver == 1 : GetSystemPowerStatus(&power) && power.SystemStatusFlag == 1;
  bool next = batteryRule && saver;
  if (next == batteryOverride)
    return;
  batteryOverride = next;
  if (next) {
    if (!paused && !parked && ready && presented && !applyingPause)
      freeze(false);
    else if (!applyingPause && !closeWithStill())
      closePlayer();
    status(L"Litely - paused for Energy Saver");
  } else if (!paused && !applyingPause)
    visibility();
}
void saveLibrary() {
  if (folder.empty())
    return;
  auto temp = folder / L"library.tmp", dest = folder / L"library.txt";

  std::ofstream bytes(temp, std::ios::binary);
  const wchar_t bom = 0xfeff;
  bytes.write((const char *)&bom, sizeof bom);
  for (auto &path : libraryFiles) {
    auto line = path.wstring() + L"\n";
    bytes.write((const char *)line.data(), line.size() * sizeof(wchar_t));
  }
  bytes.close();
  if (!bytes ||
      !MoveFileEx(temp.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING))
    throw E_FAIL;
}
void addLibrary(const fs::path &path) {
  if (path.empty())
    return;
  auto canonical = fs::weakly_canonical(path);
  for (auto &p : libraryFiles)
    if (!_wcsicmp(p.c_str(), canonical.c_str()))
      return;
  libraryFiles.push_back(canonical);
}
int selectedIndex() {
  return selectedRow < (int)libraryFiles.size() ? selectedRow : -1;
}
std::unique_ptr<Gdiplus::Bitmap> readArtwork(const fs::path &path,bool thumbnail=false){
  Gdiplus::Bitmap file(path.c_str());
  if(file.GetLastStatus()!=Gdiplus::Ok)return {};
  if(thumbnail){
    auto thumb=std::make_unique<Gdiplus::Bitmap>(106,88,PixelFormat32bppPARGB);
    Gdiplus::Graphics g(thumb.get());
    float sw=(float)file.GetWidth(),sh=(float)file.GetHeight(),scale=std::min(sw/106,sh/88);
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
    if(g.DrawImage(&file,Gdiplus::RectF(0,0,106,88),(sw-106*scale)/2,(sh-88*scale)/2,106*scale,88*scale,Gdiplus::UnitPixel)!=Gdiplus::Ok)return {};
    return thumb;
  }
  return std::unique_ptr<Gdiplus::Bitmap>(file.Clone(0,0,file.GetWidth(),file.GetHeight(),PixelFormat32bppPARGB));
}
constexpr UINT PreviewReady=WM_APP+30;
unsigned previewRequest=0;
void makePreview(const fs::path &video,const fs::path &path){
  HRESULT initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
  if(FAILED(initialized))return;
  try{
    ComPtr<IShellItemImageFactory> factory;
    HBITMAP image=nullptr;
    if(SUCCEEDED(SHCreateItemFromParsingName(video.c_str(),nullptr,IID_PPV_ARGS(&factory))) &&
       SUCCEEDED(factory->GetImage({768,432},SIIGBF_THUMBNAILONLY,&image))){
      Gdiplus::GdiplusStartupInput input;ULONG_PTR token=0;
      if(Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok){
        {
          Gdiplus::Bitmap bitmap(image,nullptr);
          CLSID encoder{0x557cf400,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
          auto temp=path;temp+=L".tmp";
          if(bitmap.Save(temp.c_str(),&encoder,nullptr)==Gdiplus::Ok)
            MoveFileEx(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING);
        }
        Gdiplus::GdiplusShutdown(token);
      }
      DeleteObject(image);
    }
    if(!fs::exists(path)){
      check(MFStartup(MF_VERSION));
      struct MediaLifetime { ~MediaLifetime(){MFShutdown();} } mediaLifetime;
      ComPtr<IMFAttributes> attributes;
      ComPtr<IMFSourceReader> reader;
      ComPtr<IMFMediaType> type,actual;
      check(MFCreateAttributes(&attributes,1));
      check(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING,TRUE));
      check(MFCreateSourceReaderFromURL(video.c_str(),attributes.Get(),&reader));
      check(reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS,FALSE));
      check(reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM,TRUE));
      check(MFCreateMediaType(&type));
      check(type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video));
      check(type->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_RGB32));
      check(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM,nullptr,type.Get()));
      check(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM,&actual));
      UINT frameWidth=0,frameHeight=0;
      check(MFGetAttributeSize(actual.Get(),MF_MT_FRAME_SIZE,&frameWidth,&frameHeight));
      ComPtr<IMFSample> sample;
      for(int attempt=0;attempt<100 && !sample;attempt++){
        DWORD flags=0;
        check(reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM,0,nullptr,&flags,nullptr,&sample));
        if(flags&MF_SOURCE_READERF_ENDOFSTREAM)break;
      }
      if(sample){
        ComPtr<IMFMediaBuffer> buffer;check(sample->ConvertToContiguousBuffer(&buffer));
        BYTE *pixels=nullptr;DWORD length=0;
        check(buffer->Lock(&pixels,nullptr,&length));
        LONG stride=(LONG)MFGetAttributeUINT32(actual.Get(),MF_MT_DEFAULT_STRIDE,frameWidth*4);
        if(frameWidth && frameHeight && (unsigned long long)abs(stride)*frameHeight<=length){
          BITMAPFILEHEADER header{};BITMAPINFOHEADER info{};
          info.biSize=sizeof info;info.biWidth=frameWidth;info.biHeight=stride<0?(LONG)frameHeight:-(LONG)frameHeight;
          info.biPlanes=1;info.biBitCount=32;
          header.bfType=0x4d42;header.bfOffBits=sizeof header+sizeof info;
          header.bfSize=header.bfOffBits+frameWidth*frameHeight*4;
          auto temp=path;temp+=L".tmp";
          std::ofstream out(temp,std::ios::binary);
          out.write((char*)&header,sizeof header);out.write((char*)&info,sizeof info);
          for(UINT row=0;row<frameHeight;row++)out.write((char*)pixels+row*abs(stride),frameWidth*4);
          out.close();
          if(out)MoveFileEx(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING);
        }
        buffer->Unlock();
      }
    }
  }catch(HRESULT error){
    std::ofstream log(path.wstring()+L".error");
    log<<std::hex<<(unsigned)error;
  }catch(...){}
  CoUninitialize();
}
void requestPreview(const fs::path &video){
  auto path=thumbnailPath(video);
  if(fs::exists(path))return;

  // A decoder per missing thumbnail can exhaust memory. Two workers serve the newest requests first.
  struct Queue {
    struct Job { fs::path video,path; HWND window; unsigned request; bool running=false; };
    std::mutex mutex;
    std::list<Job> jobs;
    unsigned workers=0;
  };
  static auto shared=std::make_shared<Queue>();
  std::lock_guard<std::mutex> lock(shared->mutex);
  auto &jobs=shared->jobs;
  auto same=std::find_if(jobs.begin(),jobs.end(),[&](const auto &job){return job.path==path;});
  if(same!=jobs.end()){
    same->window=libraryWindow;
    same->request=++previewRequest;
    jobs.splice(jobs.begin(),jobs,same);
    return;
  }
  jobs.push_front({video,path,libraryWindow,++previewRequest});
  if(shared->workers==2)return;
  std::thread([queue=shared]{
    std::unique_lock<std::mutex> hold(queue->mutex);
    auto &pending=queue->jobs;
    for(;;){
      auto job=std::find_if(pending.begin(),pending.end(),[](const auto &item){return !item.running;});
      if(job==pending.end())break;
      job->running=true;
      hold.unlock();
      makePreview(job->video,job->path);
      hold.lock();
      PostMessage(job->window,PreviewReady,job->request,0);
      pending.erase(job);
    }
    --queue->workers;
  }).detach();
  ++shared->workers;
}
// Shared look for radio rows (Settings) and radio chips (Import): anti-aliased indicator, label, optional description.
void drawChoice(HDC dc,RECT r,const std::wstring &label,const wchar_t *description,bool checked,bool checkbox,
                bool enabled,bool hot,bool focus,COLORREF background){
  fillRect(dc,r,background);
  if(hot && enabled)fillRound(dc,r,cHover,4);
  int top=description?r.top+12:(r.top+r.bottom-20)/2;
  RECT box{r.left+(description?12:8),top,r.left+(description?32:28),top+20};
  auto ring=!enabled?cDisabled:RGB(142,139,157);
  COLORREF on=enabled?cAccent:cDisabled;
  if(checkbox){
    if(checked){fillRound(dc,box,on,4);paintIcon(dc,L"\uE73E",box,12,cInk);}
    else strokeRound(dc,box,ring,4,1);
  }else if(checked){
    // Windows' checked radio: a filled circle with a dark centre.
    fillRound(dc,box,on,10);RECT dot=box;InflateRect(&dot,-4,-4);fillRound(dc,dot,cInk,6);
  }else strokeRound(dc,box,ring,10,1);
  auto ink=enabled?cText:cDisabled;
  if(description){
    paintText(dc,label,{r.left+44,r.top+12,r.right-12,r.top+32},14,ink,FW_SEMIBOLD,DT_LEFT|DT_VCENTER|DT_SINGLELINE,nullptr,true);
    paintText(dc,description,{r.left+44,r.top+36,r.right-12,r.bottom-8},14,enabled?cMuted:cDisabled,FW_NORMAL,DT_LEFT|DT_WORDBREAK);
  }else paintText(dc,label,{r.left+36,r.top,r.right-6,r.bottom},14,ink,FW_NORMAL,DT_LEFT|DT_VCENTER|DT_SINGLELINE,nullptr,true);
  if(focus)focusRing(dc,r,4);
}
bool keyboardCues(HWND control){return !(SendMessage(control,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS);}
bool hovered(HWND control){POINT p;GetCursorPos(&p);return WindowFromPoint(p)==control;}
struct ButtonStyle{bool primary;COLORREF background;const wchar_t *icon=nullptr;bool left=false;COLORREF tint=CLR_INVALID;bool outline=false;bool selected=false;};
void drawButton(HDC dc,const DRAWITEMSTRUCT &d,RECT r,const ButtonStyle &style){
  bool down=(d.itemState&ODS_SELECTED)!=0,disabled=(d.itemState&ODS_DISABLED)!=0,hot=!disabled && hovered(d.hwndItem);
  int weight=style.primary || style.tint!=CLR_INVALID?FW_SEMIBOLD:FW_NORMAL;
  fillRect(dc,r,style.background);
  if(style.primary)fillRound(dc,r,disabled?cAccentOff:down?cAccentDown:hot?cAccentHot:cAccent,4);
  else if(down || hot || style.selected)fillRound(dc,r,down?cAccentPress:hot?cHover:cSelected,4);
  if(style.outline && !disabled)strokeRound(dc,r,cEdge,4,1);
  wchar_t text[128];GetWindowText(d.hwndItem,text,128);
  auto ink=disabled?cDisabled:style.primary?cInk:style.tint!=CLR_INVALID?style.tint:cText;
  RECT label=r;
  UINT align=DT_CENTER;
  if(style.icon){
    int start=r.left+12;
    if(!style.left){
      HDC measure=CreateCompatibleDC(dc);
      int textWidth=paintText(measure,text,{0,0,0,0},14,ink,weight,DT_CALCRECT|DT_SINGLELINE);
      DeleteDC(measure);start=(r.left+r.right-textWidth-24)/2;
    }
    label.left=start+24;align=DT_LEFT;
    // A link's thin icon is drawn larger so it holds up beside the semibold text.
    int iconSize=style.tint!=CLR_INVALID?16:14;
    paintIcon(dc,style.icon,{start,r.top,start+16,r.bottom},iconSize,ink,label,14,weight,TextOptical);
  }
  paintText(dc,text,label,14,ink,weight,align|DT_VCENTER|DT_SINGLELINE,nullptr,true);
  if((d.itemState&ODS_FOCUS) && !(d.itemState&ODS_NOFOCUSRECT) && keyboardCues(d.hwndItem))focusRing(dc,r,4);
}
LRESULT CALLBACK uiButtonProc(HWND w,UINT m,WPARAM a,LPARAM b,UINT_PTR,DWORD_PTR);
HBRUSH fieldBrush(){static HBRUSH brush=CreateSolidBrush(cRaised);return brush;}
HBRUSH windowBrush(){static HBRUSH brush=CreateSolidBrush(cWindow);return brush;}
void placeDip(HWND dialog,int id,int x,int y,int span,int tall){
  SetWindowPos(GetDlgItem(dialog,id),nullptr,px(x),px(y),px(span),px(tall),SWP_NOZORDER|SWP_NOACTIVATE);
}
void sizeDialog(HWND dialog,int clientWidth,int clientHeight){
  RECT frame{0,0,px(clientWidth),px(clientHeight)};
  AdjustWindowRectExForDpi(&frame,GetWindowLong(dialog,GWL_STYLE),FALSE,GetWindowLong(dialog,GWL_EXSTYLE),libraryDpi);
  RECT owner;
  // The tray opens dialogs from a hidden window. Staying on this monitor keeps the scale the caller lays out with.
  if(IsWindowVisible(GetParent(dialog)))GetWindowRect(GetParent(dialog),&owner);
  else{MONITORINFO monitor{sizeof monitor};GetMonitorInfo(MonitorFromWindow(dialog,MONITOR_DEFAULTTOPRIMARY),&monitor);owner=monitor.rcWork;}
  int w=frame.right-frame.left,h=frame.bottom-frame.top;
  SetWindowPos(dialog,nullptr,(owner.left+owner.right-w)/2,(owner.top+owner.bottom-h)/2,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
}
void themeWindow(HWND window){
  BOOL dark=TRUE;DwmSetWindowAttribute(window,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof dark);
  COLORREF caption=cWindow;DwmSetWindowAttribute(window,35,&caption,sizeof caption);
}
using DialogPainter=void(*)(HWND,HDC);
// Common dialog behavior; painter draws the dialog's own text in 96-dpi units.
INT_PTR dialogTheme(HWND dialog,UINT message,WPARAM a,LPARAM b,DialogPainter painter=nullptr){
  DpiScope scale(GetDpiForWindow(dialog));
  if(message==WM_INITDIALOG){
    themeWindow(dialog);
    for(HWND child=GetWindow(dialog,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT))SetWindowSubclass(child,uiButtonProc,1,0);
  }
  if(message==WM_CTLCOLORDLG || message==WM_CTLCOLORSTATIC || message==WM_CTLCOLORBTN){
    SetTextColor((HDC)a,cText);SetBkColor((HDC)a,cWindow);return (INT_PTR)windowBrush();
  }
  if(message==WM_CTLCOLOREDIT){SetTextColor((HDC)a,cText);SetBkColor((HDC)a,cRaised);return (INT_PTR)fieldBrush();}
  if(message==WM_ERASEBKGND)return TRUE;
  if(message==WM_PAINT){
    PAINTSTRUCT ps;HDC screen=BeginPaint(dialog,&ps);
    RECT client;GetClientRect(dialog,&client);
    HDC dc=CreateCompatibleDC(screen);HBITMAP bitmap=CreateCompatibleBitmap(screen,client.right,client.bottom);
    auto old=SelectObject(dc,bitmap);
    FillRect(dc,&client,windowBrush());
    for(HWND child=GetWindow(dialog,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)){
      wchar_t cls[16];GetClassName(child,cls,16);
      if(_wcsicmp(cls,L"Edit"))continue;
      RECT field;GetWindowRect(child,&field);MapWindowPoints(nullptr,dialog,(POINT*)&field,2);
      field=units(field);InflateRect(&field,10,8);
      fillRound(dc,field,cRaised,4);
      strokeRound(dc,field,GetFocus()==child?cAccent:cLine,4,1);
    }
    if(painter)painter(dialog,dc);
    BitBlt(screen,0,0,client.right,client.bottom,dc,0,0,SRCCOPY);
    SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);
    EndPaint(dialog,&ps);return TRUE;
  }
  if(message==WM_COMMAND && (HIWORD(a)==EN_SETFOCUS || HIWORD(a)==EN_KILLFOCUS))InvalidateRect(dialog,nullptr,FALSE);
  if(message==WM_DRAWITEM){
    auto &d=*(DRAWITEMSTRUCT*)b;
    if(d.CtlType!=ODT_BUTTON)return FALSE;
    HDC target=d.hDC;RECT bounds=d.rcItem;
    HDC dc=CreateCompatibleDC(target);HBITMAP bitmap=CreateCompatibleBitmap(target,bounds.right,bounds.bottom);
    auto old=SelectObject(dc,bitmap);
    bool link=d.CtlID==321;
    drawButton(dc,d,units(bounds),{d.CtlID==IDOK,cWindow,nullptr,false,link?cAccent:CLR_INVALID,d.CtlID!=IDOK && !link});
    BitBlt(target,0,0,bounds.right,bounds.bottom,dc,0,0,SRCCOPY);
    SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);
    return TRUE;
  }
  return FALSE;
}
const wchar_t *removeName=L"";
bool removeCopy=false;
void paintRemove(HWND,HDC dc){
  // A long name is shortened inside the quotes, so the question always ends visibly.
  std::wstring name=removeName,title;
  for(size_t keep=name.size();;keep--){
    auto part=name.substr(0,keep);
    while(!part.empty() && part.back()==L' ')part.pop_back();
    title=L"Remove “"+part+(keep<name.size()?L"…":L"")+L"”?";
    if(!keep || paintText(dc,title,{0,0,0,0},20,0,FW_SEMIBOLD,DT_CALCRECT|DT_SINGLELINE,textFace())<=352)break;
  }
  paintText(dc,title,{24,24,376,52},20,cText,FW_SEMIBOLD,DT_LEFT|DT_TOP|DT_SINGLELINE,textFace());
  paintText(dc,removeCopy?L"Litely deletes its playback copy. Your original video is kept.":L"The video file stays where it is. You can add it again.",{24,64,376,108},14,cMuted,FW_NORMAL,DT_LEFT|DT_WORDBREAK);
}
// Deletes what Litely made for a removed video: its stills, its battery copy and, for a playback copy, the copy itself.
void deleteMadeFiles(const fs::path &video){
  std::error_code ignored;
  auto key=posterPath(video).stem().wstring(),prefix=key+L".";
  // The still Windows shows stays, or the desktop would lose its background; unknown when monitors differ.
  ComPtr<IDesktopWallpaper> wallpaper;PWSTR current=nullptr;std::wstring shown;
  bool known=SUCCEEDED(CoCreateInstance(CLSID_DesktopWallpaper,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&wallpaper))) &&
             wallpaper->GetWallpaper(nullptr,&current)==S_OK && current;
  if(current)shown=current;
  CoTaskMemFree(current);
  // Before 24H2 each virtual desktop keeps its own wallpaper, which may still be this still.
  RTL_OSVERSIONINFOW version{sizeof version};
  known=known && RtlGetVersion(&version)==0 && version.dwBuildNumber>=26100;
  auto stillPath=folder/(key+L".bmp");
  std::vector<fs::path> made;
  for(auto &entry:fs::directory_iterator(folder,ignored)){
    auto name=entry.path().filename().wstring();
    bool still=!_wcsicmp(entry.path().c_str(),stillPath.c_str());
    if(!_wcsnicmp(name.c_str(),prefix.c_str(),prefix.size()) && (!still || (known && _wcsicmp(stillPath.c_str(),shown.c_str()))))
      made.push_back(entry.path());
  }
  // This video's folder holds its battery copy and the playback copies made from it, which may still be Library entries.
  auto own=folder/L"optimized"/key;
  for(auto &entry:fs::recursive_directory_iterator(own,ignored))
    if(entry.is_regular_file(ignored) && std::none_of(libraryFiles.begin(),libraryFiles.end(),
         [&](const fs::path &kept){return !_wcsicmp(kept.c_str(),fs::weakly_canonical(entry.path(),ignored).c_str());}))
      made.push_back(entry.path());
  for(auto &path:made)fs::remove(path,ignored);
  for(auto &entry:fs::directory_iterator(own,ignored))fs::remove(entry.path(),ignored);
  fs::remove(own,ignored);
  if(isPlaybackCopy(video)){
    fs::remove(video,ignored);
    fs::remove(video.parent_path(),ignored);
    fs::remove(video.parent_path().parent_path(),ignored);
  }
  WritePrivateProfileString(L"names",key.c_str(),nullptr,namesFile().c_str());
  WritePrivateProfileString(L"details",key.c_str(),nullptr,detailsFile().c_str());
}
// The Library as saved in library.txt: UTF-16 with a byte-order mark, one path per line.
std::vector<fs::path> savedLibrary(){
  std::vector<fs::path> paths;
  std::ifstream in(folder/L"library.txt",std::ios::binary);
  std::vector<char> bytes((std::istreambuf_iterator<char>(in)),{});
  if(bytes.size()<2 || bytes.size()%2)return paths;
  std::wstring text(bytes.size()/2,L'\0');
  memcpy(text.data(),bytes.data(),bytes.size());
  size_t start=1;
  for(size_t i=1;i<=text.size();i++)
    if(i==text.size() || text[i]==L'\n'){
      // A hand-edited file may end lines with \r\n.
      size_t end=i>start && text[i-1]==L'\r'?i-1:i;
      if(end>start)paths.push_back(text.substr(start,end-start));
      start=i+1;
    }
  return paths;
}
// Deletes what Litely made for videos no longer in the Library: removing a video keeps the still Windows shows, and older versions left more.
// Only files untouched for a day go, so nothing an import or a pause is writing.
void sweepLeftovers(std::vector<fs::path> keepVideos){
  HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
  std::error_code ignored;
  auto library=savedLibrary();
  keepVideos.insert(keepVideos.end(),library.begin(),library.end());
  std::set<std::wstring> keep;
  for(auto &video:keepVideos)if(!video.empty())keep.insert(posterPath(video).stem().wstring());
  // Stills Windows shows stay. Before 24H2 other virtual desktops may show one, so no still goes there.
  std::vector<std::wstring> shown;
  bool stillsKnown=false;
  RTL_OSVERSIONINFOW version{sizeof version};
  ComPtr<IDesktopWallpaper> wallpaper;
  UINT monitors=0;
  if(RtlGetVersion(&version)==0 && version.dwBuildNumber>=26100 &&
     SUCCEEDED(CoCreateInstance(CLSID_DesktopWallpaper,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&wallpaper))) &&
     SUCCEEDED(wallpaper->GetMonitorDevicePathCount(&monitors))){
    stillsKnown=true;
    for(UINT i=0;i<monitors;i++){
      PWSTR id=nullptr,path=nullptr;
      if(SUCCEEDED(wallpaper->GetMonitorDevicePathAt(i,&id)) && SUCCEEDED(wallpaper->GetWallpaper(id,&path)) && path)shown.push_back(path);
      else stillsKnown=false;
      CoTaskMemFree(id);CoTaskMemFree(path);
    }
  }
  auto old=[&](const fs::path &path){
    std::error_code error;
    auto written=fs::last_write_time(path,error);
    return !error && fs::file_time_type::clock::now()-written>std::chrono::hours(24);
  };
  std::vector<fs::path> gone;
  for(auto &entry:fs::directory_iterator(folder,ignored)){
    auto name=entry.path().filename().wstring();
    if(!entry.is_regular_file(ignored) || !old(entry.path()) ||
       std::any_of(shown.begin(),shown.end(),[&](const std::wstring &s){return !_wcsicmp(s.c_str(),entry.path().c_str());}))
      continue;
    auto stem=name.substr(0,name.find(L'.'));
    bool still=!_wcsicmp(name.c_str(),(stem+L".bmp").c_str());
    if((name.size()>4 && !_wcsicmp(name.c_str()+name.size()-4,L".tmp")) ||
       (!_wcsicmp(name.c_str(),L"paused.bmp") && stillsKnown) ||
       (!_wcsnicmp(name.c_str(),L"wallpaper-",10) && !keep.count(stem) && (!still || stillsKnown)))
      gone.push_back(entry.path());
  }
  for(auto &entry:fs::directory_iterator(folder/L"optimized",ignored)){
    auto prefix=entry.path().wstring()+L"\\";
    if(!entry.is_directory(ignored) || keep.count(entry.path().filename().wstring()) || !old(entry.path()) ||
       std::any_of(keepVideos.begin(),keepVideos.end(),[&](const fs::path &v){return !_wcsnicmp(v.c_str(),prefix.c_str(),prefix.size());}))
      continue;
    gone.push_back(entry.path());
  }
  for(auto &path:gone)fs::remove_all(path,ignored);
  if(SUCCEEDED(com))CoUninitialize();
}
INT_PTR CALLBACK removeProc(HWND w,UINT m,WPARAM a,LPARAM b){
  if(m==WM_INITDIALOG){
    removeName=reinterpret_cast<const wchar_t*>(b);
    DpiScope scale(GetDpiForWindow(w));
    sizeDialog(w,400,184);placeDip(w,IDCANCEL,280,128,96,32);placeDip(w,IDOK,176,128,96,32);
  }
  if(auto result=dialogTheme(w,m,a,b,paintRemove))return result;
  if(m==WM_INITDIALOG){SetFocus(GetDlgItem(w,IDCANCEL));return FALSE;}
  if(m==WM_COMMAND && (LOWORD(a)==IDOK || LOWORD(a)==IDCANCEL)){EndDialog(w,LOWORD(a));return TRUE;}
  return FALSE;
}
struct ImportJob {
  fs::path original, result;
  std::unique_ptr<Transcode> copy;
  HelperConversion helper;
  DWORD width=0,height=0,rate=0;
  ULONGLONG duration=0,bytes=0;
  int percent=-1,tick=0;
};
ImportJob *activeImport=nullptr;
// Fitted to Litely playing 720p to 1440p as the wallpaper (Task Manager's figures); Litely's own copies,
// lowest-memory or not, need far less video memory than most original files.
double videoMemory(double megapixels,bool copy){return copy?10.7+6.6*megapixels:8.4+21.1*megapixels;}
double processMemory(double megapixels,double fps,bool copy){return copy?21.4+.7*megapixels+2.8*megapixels*fps/30:25+2.4*megapixels+2.5*megapixels*fps/30;}
double importScale(const ImportJob &job,int limit){
  if(!limit || !job.width || !job.height)return 1;
  return std::min({1.,limit/(double)job.height,limit*16/9./job.width});
}
int chosenLimit(HWND w){return IsDlgButtonChecked(w,302)?1080:IsDlgButtonChecked(w,303)?720:0;}
bool convertChoice(HWND w){return chosenLimit(w) || IsDlgButtonChecked(w,306) || IsDlgButtonChecked(w,308);}
void paintImport(HWND w,HDC dc){
  auto &job=*activeImport;
  paintText(dc,job.original.filename().wstring(),{24,24,436,52},20,cText,FW_SEMIBOLD,DT_LEFT|DT_TOP|DT_SINGLELINE,textFace());
  std::wstring facts;
  auto add=[&](const std::wstring &fact){facts+=(facts.empty()?L"":L"  ·  ")+fact;};
  wchar_t text[160];
  if(job.width && job.height){swprintf_s(text,L"%lu × %lu",job.width,job.height);add(text);}
  if(job.rate){swprintf_s(text,job.rate%1000?L"%.2f fps":L"%.0f fps",job.rate/1000.);add(text);}
  if(job.duration){auto s=job.duration/10000000;swprintf_s(text,L"%llu:%02llu",s/60,s%60);add(text);}
  if(job.bytes){bool gb=job.bytes>=1000000000,mb=job.bytes>=1000000;swprintf_s(text,gb?L"%.1f GB":mb?L"%.0f MB":L"%.0f KB",job.bytes/(gb?1e9:mb?1e6:1e3));add(text);}
  paintText(dc,facts,{24,56,436,72},12,cSmall);
  paintText(dc,L"Resolution",{24,86,436,106},14,cText,FW_SEMIBOLD);
  paintText(dc,L"Frame rate",{24,156,436,176},14,cText,FW_SEMIBOLD);
  paintText(dc,L"Playback",{24,226,436,246},14,cText,FW_SEMIBOLD);
  bool lowest=IsDlgButtonChecked(w,308)!=0;
  RECT box{24,296,436,452};
  fillRound(dc,box,cRaised,8);
  paintText(dc,L"Estimated while playing, with the Library closed",{40,310,420,326},12,cSmall);
  if(!job.width || !job.height || !job.rate){
    paintText(dc,L"Windows couldn't read this video's size or frame rate, so Litely can't estimate savings.",{40,336,420,400},14,cSoft,FW_NORMAL,DT_LEFT|DT_WORDBREAK);
  }else{
    double scale=importScale(job,chosenLimit(w)),before=job.width*(double)job.height/1e6,after=before*scale*scale;
    double fps=job.rate/1000.,next=IsDlgButtonChecked(w,306)?std::min(30.,fps):fps;
    struct Row{const wchar_t *label;double from,to;const wchar_t *unit;};
    bool copy=convertChoice(w) || needsCopy(job.original);
    Row rows[]={{L"Video memory",videoMemory(before,false),videoMemory(after,copy),L" MiB"},
                {L"RAM",processMemory(before,fps,false),processMemory(after,next,copy),L" MiB"},
                {L"Frames per second",fps,next,L""}};
    for(int k=0;k<3;k++){
      auto &row=rows[k];int y=336+k*38;
      paintText(dc,row.label,{40,y-1,240,y+19},14,cSoft);
      bool approx=*row.unit!=0;
      // Frame rates keep their decimals (12.5, 29.97); memory estimates are whole MiB.
      auto number=[&](double v){
        wchar_t n[32];double r=std::round(v*100)/100;
        swprintf_s(n,approx || r==std::round(r)?L"%.0f":std::abs(r*10-std::round(r*10))<1e-6?L"%.1f":L"%.2f",r);
        return (approx?L"≈":L"")+std::wstring(n)+row.unit;
      };
      wcscpy_s(text,(row.to==row.from?number(row.from):number(row.from)+L"  →  "+number(row.to)).c_str());
      paintText(dc,text,{196,y-1,360,y+19},14,cText,FW_NORMAL,DT_RIGHT|DT_SINGLELINE);
      double ratio=row.from>0?row.to/row.from:1;
      if(ratio<.995)swprintf_s(text,L"−%.0f%%",(1-ratio)*100);else wcscpy_s(text,L"Same");
      paintText(dc,text,{364,y-1,420,y+19},14,ratio<.995?cAccent:cMuted,FW_SEMIBOLD,DT_RIGHT|DT_SINGLELINE);
      RECT track{40,y+23,420,y+28};
      fillRound(dc,track,cLine,2.5f);
      RECT fill=track;fill.right=fill.left+std::max(5,(int)((track.right-track.left)*ratio));
      fillRound(dc,fill,ratio<.995?cAccent:RGB(142,139,157),2.5f);
    }
  }
  RECT note{24,458,436,476};
  if(job.copy){
    if(job.percent>=0)swprintf_s(text,L"Converting…  %d%%",job.percent);else wcscpy_s(text,L"Converting…");
    paintText(dc,text,note,12,cSoft);
    RECT track{24,482,436,487};
    fillRound(dc,track,cLine,2.5f);
    RECT fill=track;
    if(job.percent>=0)fill.right=fill.left+std::max(5,(int)(track.right-track.left)*job.percent/100);
    else{int span=(track.right-track.left)/4,offset=(job.tick*12)%(track.right-track.left+span)-span;
         fill.left=std::max(track.left,track.left+offset);fill.right=std::min(track.right,track.left+offset+span);}
    if(fill.right>fill.left)fillRound(dc,fill,cAccent,2.5f);
  }else paintText(dc,lowest?L"Creates a larger copy that needs the least memory. Your original file is kept.":
                     convertChoice(w) || needsCopy(job.original)?L"Creates an H.264 playback copy in Litely's folder. Your original file is kept.":
                                     L"Plays your file directly. Nothing is copied.",note,12,cSmall);
}
void stopConversion(ImportJob &job,bool cancelled){
  if(job.copy){helperStop(job.helper,*job.copy,cancelled);job.copy.reset();}
  std::error_code ignored;
  if(cancelled){
    auto dir=job.result.parent_path();
    std::vector<fs::path> scratch;
    for(auto &entry:fs::directory_iterator(dir,ignored))
      if(entry.is_directory(ignored))scratch.push_back(entry.path());
    for(auto &path:scratch)fs::remove_all(path,ignored);
    fs::remove(dir,ignored);fs::remove(dir.parent_path(),ignored);
  }
}
fs::path copyDirectory(const fs::path &original){
  return folder/L"optimized"/posterPath(original).stem()/std::to_wstring(fs::last_write_time(original).time_since_epoch().count());
}
bool batteryFps=false,batteryCopyFailed=false;
// The battery copy runs in its own Litely process, so the encoder's memory goes back to Windows when it exits; main.cpp waits on it.
HANDLE batteryCopyProcess=nullptr;
fs::path batteryCopyVideo,batteryCopyTarget;
bool lowestCopy(const fs::path &video){
  auto stem=video.stem().wstring();
  return stem.size()>7 && !stem.compare(stem.size()-7,7,L"-lowmem");
}
fs::path batteryCopyPath(const fs::path &video){
  std::error_code ignored;
  if(video.empty() || !fs::exists(video,ignored))return {};
  return copyDirectory(video)/(video.stem().wstring()+(lowestCopy(video)?L"-original-30fps-lowmem.mp4":L"-original-30fps.mp4"));
}
int testPower=[]{
  wchar_t value[16]{};
  return GetEnvironmentVariableW(L"LITELY_TEST_POWER",value,16)?int(!wcscmp(value,L"battery")):-1;
}();
bool onBattery(){
  if(testPower>=0)return testPower==1;
  SYSTEM_POWER_STATUS power{};
  return GetSystemPowerStatus(&power) && power.ACLineStatus==0;
}
fs::path playFile(){
  std::error_code ignored;
  if(batteryFps && onBattery()){
    auto copy=batteryCopyPath(source);
    if(!copy.empty() && fs::exists(copy,ignored))return copy;
  }
  return source;
}
void visibility();
// Swaps only the decoder's file when it can, so the last frame stays on screen.
void updatePlayFile(){
  auto next=playFile();
  if(!playerOpen() || next==playingFile)return;
  swapPending=true;swapAt=position;
  swapKept=leanActive && ready;
  if(swapKept){
    playingFile=next;
    leanRestart(next,position);
  }else closePlayer();
  visibility();
}
void stopBatteryCopy(bool cancelled){
  ImportJob job;
  job.result=batteryCopyTarget;
  if(batteryCopyProcess){
    if(cancelled)TerminateProcess(batteryCopyProcess,1);
    WaitForSingleObject(batteryCopyProcess,INFINITE);
    CloseHandle(batteryCopyProcess);
  }
  if(!job.result.empty()){
    if(cancelled){auto part=job.result;part+=L".part";DeleteFileW(part.c_str());}
    stopConversion(job,cancelled);
  }
  batteryCopyProcess=nullptr;batteryCopyVideo.clear();batteryCopyTarget.clear();
}
bool startBatteryCopy(const fs::path &copy){
  // Closed when Litely exits or crashes, which ends the copy with it.
  static HANDLE job=[]{
    HANDLE created=CreateJobObjectW(nullptr,nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(created)SetInformationJobObject(created,JobObjectExtendedLimitInformation,&limits,sizeof limits);
    return created;
  }();
  std::wstring exe(32768,L'\0');
  DWORD length=GetModuleFileNameW(nullptr,exe.data(),32768);
  if(!length || length>=32768)return false;
  exe.resize(length);
  std::wstring line=L"\""+exe+L"\" --convert \""+source.wstring()+L"\" \""+copy.wstring()+L"\" 0 1 "+(lowestCopy(source)?L"1":L"0");
  STARTUPINFOW start{sizeof start};start.dwFlags=STARTF_FORCEOFFFEEDBACK;
  PROCESS_INFORMATION child{};
  if(!CreateProcessW(exe.c_str(),line.data(),nullptr,nullptr,FALSE,BELOW_NORMAL_PRIORITY_CLASS|CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,nullptr,&start,&child))return false;
  if(job)AssignProcessToJobObject(job,child.hProcess);
  ResumeThread(child.hThread);
  CloseHandle(child.hThread);
  batteryCopyProcess=child.hProcess;batteryCopyTarget=copy;
  return true;
}
void refreshSettings();
void updateBatteryCopy(){
  std::error_code ignored;
  auto copy=batteryFps && !batteryCopyFailed?batteryCopyPath(source):fs::path();
  DWORD rate=0;
  bool wanted=!copy.empty() && !fs::exists(copy,ignored);
  if(wanted){readVideoDetails(source,nullptr,nullptr,&rate);wanted=rate>30500;}
  if(batteryCopyProcess && (!wanted || batteryCopyVideo!=source))stopBatteryCopy(true);
  if(!wanted || batteryCopyProcess)return;
  batteryCopyVideo=source;
  if(startBatteryCopy(copy))return;
  stopBatteryCopy(true);
  batteryCopyFailed=true;
  refreshSettings();
}
void finishBatteryCopy(){
  DWORD code=1;
  GetExitCodeProcess(batteryCopyProcess,&code);
  std::error_code ignored;
  auto copy=batteryCopyPath(batteryCopyVideo);
  bool made=code==0 && !copy.empty() && fs::exists(copy,ignored);
  stopBatteryCopy(!made);
  if(!made)batteryCopyFailed=true;
  else updatePlayFile();
  refreshSettings();
}
const wchar_t *unreadableVideo=L"Windows couldn't read this video. The file may be incomplete or damaged, such as an unfinished download.";
// Names the missing Store extension when Windows recognised the video's format but has no decoder for it.
std::wstring conversionError(const Transcode &copy){
  std::wstring unchanged=L" Your original file is unchanged.";
  if(copy.error==MF_E_UNSUPPORTED_BYTESTREAM_TYPE || copy.error==MF_E_UNSUPPORTED_FORMAT)
    return L"Windows can't open this kind of file, so Litely can't use it."+unchanged;
  if(copy.error==MF_E_TOPO_CODEC_NOT_FOUND || copy.error==MF_E_INVALIDMEDIATYPE){
    struct Codec{GUID format;const wchar_t *name,*extension;};
    const Codec codecs[]={{MFVideoFormat_HEVC,L"HEVC",L"HEVC Video Extensions"},{MFVideoFormat_AV1,L"AV1",L"AV1 Video Extension"},
                          {MFVideoFormat_VP90,L"VP9",L"VP9 Video Extensions"},{MFVideoFormat_MPEG2,L"MPEG-2",L"MPEG-2 Video Extension"}};
    for(auto &codec:codecs)
      if(copy.codec==codec.format)
        return L"This video uses "+std::wstring(codec.name)+L", which Windows can't decode yet. Install "+codec.extension+
               L" from the Microsoft Store, then add the video again."+unchanged;
    return L"Windows doesn't have a decoder for this video's format, so Litely can't convert it."+unchanged;
  }
  // A cut-off file fails with varying errors, but always before a single frame is read.
  if(!copy.decoded)return unreadableVideo+unchanged;
  return L"Litely couldn't convert this video."+unchanged;
}
INT_PTR CALLBACK importProc(HWND w,UINT msg,WPARAM a,LPARAM b){
  auto job=reinterpret_cast<ImportJob*>(GetWindowLongPtr(w,DWLP_USER));
  if(msg==WM_INITDIALOG){
    SetWindowLongPtr(w,DWLP_USER,b);
    job=activeImport=reinterpret_cast<ImportJob*>(b);
    readVideoDetails(job->original,&job->width,&job->height,&job->rate,&job->duration);
    std::error_code ignored;job->bytes=fs::file_size(job->original,ignored);
    DpiScope scale(GetDpiForWindow(w));
    sizeDialog(w,460,550);
    placeDip(w,301,16,110,174,32);placeDip(w,302,192,110,110,32);placeDip(w,303,306,110,110,32);
    placeDip(w,305,16,180,174,32);placeDip(w,306,192,180,110,32);
    placeDip(w,307,16,250,174,32);placeDip(w,308,192,250,150,32);
    placeDip(w,IDCANCEL,340,494,96,32);placeDip(w,IDOK,236,494,96,32);
    std::wstring original=L"Original";
    if(job->height)original+=L" ("+std::to_wstring(job->height)+L"p)";
    SetDlgItemText(w,301,original.c_str());
    wchar_t rate[48]=L"Original";
    if(job->rate)swprintf_s(rate,!(job->rate%1000)?L"Original (%.0f fps)":!(job->rate%100)?L"Original (%.1f fps)":L"Original (%.2f fps)",job->rate/1000.);
    SetDlgItemText(w,305,rate);
    bool known=job->width && job->height;
    EnableWindow(GetDlgItem(w,302),!known || importScale(*job,1080)<1);
    EnableWindow(GetDlgItem(w,303),!known || importScale(*job,720)<1);
    EnableWindow(GetDlgItem(w,306),!job->rate || job->rate>30500);
    CheckRadioButton(w,301,303,301);CheckRadioButton(w,305,306,305);CheckRadioButton(w,307,308,308);
  }
  if(auto result=dialogTheme(w,msg,a,b,paintImport))return result;
  if(!job)return FALSE;
  if(msg==WM_INITDIALOG){SetFocus(GetDlgItem(w,301));return FALSE;}
  if(msg==WM_DESTROY && job->copy){KillTimer(w,1);stopConversion(*job,true);return FALSE;}
  if(msg==WM_NOTIFY){
    auto header=reinterpret_cast<NMHDR*>(b);
    if(header->code==NM_CUSTOMDRAW && header->idFrom>=301 && header->idFrom<=308){
      auto &draw=*reinterpret_cast<NMCUSTOMDRAW*>(b);
      if(draw.dwDrawStage!=CDDS_PREPAINT){SetWindowLongPtr(w,DWLP_MSGRESULT,CDRF_DODEFAULT);return TRUE;}
      DpiScope scale(GetDpiForWindow(w));
      RECT bounds;GetClientRect(header->hwndFrom,&bounds);
      HDC dc=CreateCompatibleDC(draw.hdc);HBITMAP bitmap=CreateCompatibleBitmap(draw.hdc,bounds.right,bounds.bottom);
      auto old=SelectObject(dc,bitmap);
      wchar_t label[64];GetWindowText(header->hwndFrom,label,64);
      drawChoice(dc,units(bounds),label,nullptr,IsDlgButtonChecked(w,(int)header->idFrom)==BST_CHECKED,false,
                 IsWindowEnabled(header->hwndFrom)!=0,hovered(header->hwndFrom),
                 (draw.uItemState&CDIS_FOCUS) && keyboardCues(header->hwndFrom),cWindow);
      BitBlt(draw.hdc,0,0,bounds.right,bounds.bottom,dc,0,0,SRCCOPY);
      SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);
      SetWindowLongPtr(w,DWLP_MSGRESULT,CDRF_SKIPDEFAULT);return TRUE;
    }
  }
  if(msg==WM_COMMAND && LOWORD(a)>=301 && LOWORD(a)<=308){
    for(int id=301;id<=308;id++)InvalidateRect(GetDlgItem(w,id),nullptr,FALSE);
    InvalidateRect(w,nullptr,FALSE);return TRUE;
  }
  if(msg==WM_TIMER && job->copy){
    job->tick++;
    if(WaitForSingleObject(job->helper.process,0)==WAIT_OBJECT_0){
      DWORD code=helperStop(job->helper,*job->copy,false);
      auto problem=conversionError(*job->copy);
      KillTimer(w,1);stopConversion(*job,false);
      std::error_code ignored;
      if(code || !fs::exists(job->result,ignored)){
        stopConversion(*job,true);
        MessageBox(w,problem.c_str(),L"Litely",MB_ICONERROR);
        EndDialog(w,0);
      }else EndDialog(w,1);
      return TRUE;
    }
    job->percent=job->helper.shared->percent;
    DpiScope scale(GetDpiForWindow(w));
    RECT bar{px(24),px(454),px(436),px(490)};InvalidateRect(w,&bar,FALSE);
    return TRUE;
  }
  if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(a)==IDCANCEL)){
    if(job->copy){KillTimer(w,1);stopConversion(*job,true);}
    EndDialog(w,0);return TRUE;
  }
  if(msg!=WM_COMMAND || LOWORD(a)!=IDOK || job->copy)return FALSE;
  bool cap=IsDlgButtonChecked(w,306)!=0;
  int limit=chosenLimit(w);
  if(!convertChoice(w) && !needsCopy(job->original)){
    // Kept as-is, a file Windows can't open would only fail later as a wallpaper.
    DWORD wide=0,tall=0,rate=0;ULONGLONG length=0;
    if(!videoFacts(job->original,wide,tall,rate,length)){MessageBox(w,unreadableVideo,L"Litely",MB_ICONERROR);return TRUE;}
    job->result=job->original;EndDialog(w,1);return TRUE;
  }
  std::wstring size=std::to_wstring(limit),suffix=limit?size+L"p":L"original";
  bool lowest=IsDlgButtonChecked(w,308)!=0;
  if(cap)suffix+=L"-30fps";
  if(lowest)suffix+=L"-lowmem";
  auto dir=copyDirectory(job->original);
  job->result=dir/(job->original.stem().wstring()+L"-"+suffix+L".mp4");
  if(fs::exists(job->result)){EndDialog(w,1);return TRUE;}
  job->copy=std::make_unique<Transcode>();
  job->copy->source=job->original;job->copy->destination=job->result;
  job->copy->limit=limit;job->copy->cap=cap;job->copy->lowest=lowest;
  if(!helperStart(job->helper,*job->copy)){
    job->copy.reset();
    MessageBox(w,L"Could not start the conversion.",L"Litely",MB_ICONERROR);return TRUE;
  }
  for(int id:{301,302,303,305,306,307,308,IDOK})EnableWindow(GetDlgItem(w,id),FALSE);
  SetFocus(GetDlgItem(w,IDCANCEL));
  SetTimer(w,1,100,nullptr);InvalidateRect(w,nullptr,FALSE);
  return TRUE;
}
// Picks a video and shows the Import window. Returns the file to play, or nothing when cancelled.
fs::path importVideo(HWND owner,const wchar_t *initialDir){
  wchar_t path[32768]{};
  auto filter=videoFilter();
  OPENFILENAME of{sizeof of};
  of.hwndOwner=owner;
  of.lpstrFilter=filter.c_str();
  of.lpstrFile=path;
  of.nMaxFile=32768;
  of.lpstrInitialDir=initialDir;
  of.Flags=OFN_EXPLORER|OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR;
  if(!GetOpenFileName(&of))return {};
  ImportJob job{fs::path(path),{}};
  // The Import window draws with GDI+, which the tray menu's path hasn't started.
  Gdiplus::GdiplusStartupInput input;ULONG_PTR token=0;
  bool drawing=Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok;
  auto chosen=DialogBoxParam(instance,MAKEINTRESOURCE(300),owner,importProc,(LPARAM)&job);
  activeImport=nullptr;
  if(!libraryWindow)freeDrawingCaches();
  if(drawing)Gdiplus::GdiplusShutdown(token);
  if(chosen!=1)return {};
  if(job.result!=job.original){
    auto key=posterPath(job.result).stem().wstring();
    WritePrivateProfileString(L"names",key.c_str(),displayName(job.original).c_str(),namesFile().c_str());
    nameCache.clear();
  }
  return job.result;
}
INT_PTR CALLBACK renameProc(HWND dialog,UINT message,WPARAM a,LPARAM b){
  if(message==WM_INITDIALOG){
    DpiScope scale(GetDpiForWindow(dialog));
    sizeDialog(dialog,400,170);
    placeDip(dialog,201,34,62,332,20);placeDip(dialog,IDCANCEL,280,114,96,32);placeDip(dialog,IDOK,176,114,96,32);
    SendDlgItemMessage(dialog,201,WM_SETFONT,(WPARAM)CreateFont(-px(14),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,textFace()),FALSE);
  }
  if(auto themed=dialogTheme(dialog,message,a,b,[](HWND,HDC dc){paintText(dc,L"Name shown in your library",{24,24,376,44},14,cText,FW_SEMIBOLD);}))return themed;
  if(message==WM_INITDIALOG){
    auto name=reinterpret_cast<const wchar_t*>(b);
    SetDlgItemText(dialog,201,name);
    SendDlgItemMessage(dialog,201,EM_SETLIMITTEXT,200,0);
    SendDlgItemMessage(dialog,201,EM_SETSEL,0,-1);
    SetFocus(GetDlgItem(dialog,201));
    return FALSE;
  }
  if(message==WM_DESTROY){DeleteObject((HFONT)SendDlgItemMessage(dialog,201,WM_GETFONT,0,0));return FALSE;}
  if(message==WM_COMMAND){
    if(LOWORD(a)==IDCANCEL){EndDialog(dialog,0);return TRUE;}
    if(LOWORD(a)==IDOK){
      wchar_t name[201];GetDlgItemText(dialog,201,name,201);
      std::wstring value=name;
      auto first=value.find_first_not_of(L" \t\r\n");
      if(first==std::wstring::npos)return TRUE;
      value=value.substr(first,value.find_last_not_of(L" \t\r\n")-first+1);
      int i=selectedIndex();
      if(i<0)return TRUE;
      auto key=posterPath(libraryFiles[i]).stem().wstring();
      nameCache.clear();
      if(!WritePrivateProfileString(L"names",key.c_str(),value.c_str(),namesFile().c_str())){
        MessageBox(dialog,L"Could not save the name.",L"Litely",MB_ICONERROR);return TRUE;
      }
      EndDialog(dialog,1);return TRUE;
    }
  }
  return FALSE;
}
void updateActionLabel();

void loadPreview() {
  dropScaled(quickPreview);
  previewScaled.of=nullptr;
  previewImage.reset();
  int i = selectedIndex();
  if (i >= 0 && i < (int)libraryFiles.size()) {
    auto image = artworkPath(libraryFiles[i]);
    requestPreview(libraryFiles[i]);
    if (fs::exists(image)) {
      auto bitmap = readArtwork(image);
      if (bitmap)
        previewImage = std::move(bitmap);
    }
  }
  BOOL motion = TRUE;
  SystemParametersInfo(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0);
  motion=motion && !settingsPage;
  // Switching again mid-fade keeps the picture that is mostly on screen underneath, so fast clicks don't flash.
  if(motion && previewScaled.bitmap && (switchFade>=.5f || !previewFrom.bitmap)){dropScaled(previewFrom);previewFrom=previewScaled;previewScaled=ScaledPreview{};}
  if(!motion)dropScaled(previewFrom);
  switchFade = motion ? 0.f : 1.f;
  switchStart = std::chrono::steady_clock::now();
  switchProgress = 0;
  if (motion)
    SetTimer(libraryWindow, 2, USER_TIMER_MINIMUM, nullptr);
  updateActionLabel();
  InvalidateRect(libraryWindow, nullptr, FALSE);
}
void placeList();
void scrollReveal(int index,bool animate);
// Finished row images, so scrolling copies pixels instead of redrawing rows.
struct RowImage{HBITMAP bitmap=nullptr;unsigned key=0;int wide=0,tall=0;bool triedTile=false;};
std::vector<RowImage> rowCache;
std::vector<std::unique_ptr<Gdiplus::Bitmap>> tileImages;
void clearRowCache(){
  for(auto &row:rowCache)if(row.bitmap)DeleteObject(row.bitmap);
  rowCache.clear();
  tileImages.clear();
}
void dropRow(int i){
  if(i>=0 && i<(int)rowCache.size()){
    if(rowCache[i].bitmap)DeleteObject(rowCache[i].bitmap);
    rowCache[i]={};
  }
  if(i>=0 && i<(int)tileImages.size())tileImages[i].reset();
}
void fillList(const fs::path &preferred = source) {
  clearRowCache();
  rowImages.clear();
  videoDetails.clear();
  int selected = 0;
  for (size_t i = 0; i < libraryFiles.size(); i++) {
    videoDetails.push_back(cachedDetails(libraryFiles[i]));
    auto image=readArtwork(artworkPath(libraryFiles[i]),true);
    rowImages.push_back(std::move(image));
    if (!_wcsicmp(libraryFiles[i].c_str(), preferred.c_str()))
      selected = (int)i;
  }
  selectedRow=libraryFiles.empty()?-1:selected;
  placeList();
  scrollReveal(selectedRow,false);
  if(libraryList)InvalidateRect(libraryList,nullptr,FALSE);
  loadPreview();
}
std::wstring savingsText;
// Litely's video memory on every GPU, from the same driver statistics Task Manager reads; -1 when unavailable.
double videoMemoryMiB(){
  // The GPUs, listed again every 30 seconds rather than on every reading.
  static std::vector<LUID> cards;
  static ULONGLONG listed=0;
  if(cards.empty() || GetTickCount64()-listed>30000){
    cards.clear();listed=GetTickCount64();
    ComPtr<IDXGIFactory1> factory;
    if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))return -1;
    ComPtr<IDXGIAdapter1> adapter;
    for(UINT i=0;factory->EnumAdapters1(i,&adapter)==S_OK;i++,adapter.Reset()){
      DXGI_ADAPTER_DESC1 about;
      if(SUCCEEDED(adapter->GetDesc1(&about)))cards.push_back(about.AdapterLuid);
    }
  }
  ULONGLONG bytes=0;bool read=false;
  for(auto luid:cards){
    D3DKMT_QUERYSTATISTICS card{};
    card.Type=D3DKMT_QUERYSTATISTICS_ADAPTER;card.AdapterLuid=luid;
    if(D3DKMTQueryStatistics(&card)<0)continue;
    // The GPU answered; a process that hasn't used it yet has no segments to report, which is 0.
    read=true;
    ULONGLONG dedicated=0,shared=0;
    for(ULONG s=0;s<card.QueryResult.AdapterInformation.NbSegments;s++){
      D3DKMT_QUERYSTATISTICS segment{};
      segment.Type=D3DKMT_QUERYSTATISTICS_SEGMENT;segment.AdapterLuid=luid;segment.QuerySegment.SegmentId=s;
      if(D3DKMTQueryStatistics(&segment)<0)continue;
      D3DKMT_QUERYSTATISTICS mine{};
      mine.Type=D3DKMT_QUERYSTATISTICS_PROCESS_SEGMENT;mine.AdapterLuid=luid;
      mine.hProcess=GetCurrentProcess();mine.QueryProcessSegment.SegmentId=s;
      if(D3DKMTQueryStatistics(&mine)<0)continue;
      (segment.QueryResult.SegmentInformation.Aperture?shared:dedicated)+=mine.QueryResult.ProcessSegmentInformation.BytesCommitted;
    }
    // Dedicated memory, as Task Manager counts it; an integrated GPU has none, so its shared memory is the video memory.
    bytes+=dedicated?dedicated:shared;
  }
  return read?bytes/1048576.:-1;
}
// RAM as Task Manager's Memory column counts it (private working set); plain working set where Windows lacks it.
double ramMiB(){
  struct{PROCESS_MEMORY_COUNTERS_EX base;SIZE_T privateWorkingSet;ULONG64 sharedCommit;}mem{};
  mem.base.cb=sizeof mem;
  // Older Windows accepts the larger size but leaves the extra field at zero.
  if(GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS*)&mem,sizeof mem) && mem.privateWorkingSet)return mem.privateWorkingSet/1048576.;
  return mem.base.WorkingSetSize/1048576.;
}
// Usage since the Library last closed; read just before it opens, so its own window isn't counted.
ULONGLONG closedSince=GetTickCount64();
double closedCPU=cpuSeconds();
std::wstring closedValues[3];
// Main-thread cycles spent on the Library's own messages, counted by the message loop.
ULONG64 libraryCycles=0;
// Where the Library message being handled began, so its modal loops (resizing, dialogs) are counted as they run.
ULONG64 libraryDispatchStart=0;
void countLibraryCycles(){
  ULONG64 now;
  if(libraryDispatchStart && QueryThreadCycleTime(GetCurrentThread(),&now)){libraryCycles+=now-libraryDispatchStart;libraryDispatchStart=now;}
}
// RAM when the Library opened, and how much it added once settled (-1 until measured).
double closedRAM=0,libraryExtraRAM=-1;
ULONGLONG libraryOpenedAt=0;
// The wallpaper's usage without the Library window, also shown in the tray while the Library is open.
double withoutCPU=-1,withoutRAM=0,withoutGPU=-1;
void withoutWindow(double cpu,double ram,double gpu){
  if(cpu>=0)withoutCPU=cpu;
  // An estimate a little below zero would print as "-0".
  withoutRAM=std::max(0.,ram);withoutGPU=gpu;
  wchar_t reading[64];
  if(cpu>=0){swprintf_s(reading,L"%.1f%%",cpu);closedValues[0]=reading;}
  swprintf_s(reading,L"≈ %.0f MiB",withoutRAM);closedValues[1]=reading;
  if(gpu>=0){swprintf_s(reading,L"%.0f MiB",gpu);closedValues[2]=reading;}
  else closedValues[2].clear();
}
// CPU is -1 until the Library has been closed for 10 seconds, too short to average.
void closedUsage(double &cpu,double &ram,double &gpu){
  ULONGLONG now=GetTickCount64();
  SYSTEM_INFO sys;GetSystemInfo(&sys);
  cpu=now-closedSince>=10000?100000.*(cpuSeconds()-closedCPU)/(now-closedSince)/sys.dwNumberOfProcessors:-1;
  ram=ramMiB();
  gpu=videoMemoryMiB();
}
void sampleStats() {
  static fs::path measuredSource;
  static unsigned previousFrames=0, samples=0;
  static double playingCPU=0,playingRAM=0;
  static bool previousPlaying=false;

  ULONGLONG now = GetTickCount64();
  double cpu = cpuSeconds();
  double ram = ramMiB();
  SYSTEM_INFO sys;
  GetSystemInfo(&sys);
  wchar_t gpu[64] = L"0 MiB";
  double video = videoMemoryMiB();
  if (video < 0)
    wcscpy_s(gpu, L"Unavailable");
  else
    swprintf_s(gpu, L"%.1f MiB", video);
  double percent = lastSample && now > lastSample
                       ? 100000. * (cpu - lastCPU) / (now - lastSample) /
                             sys.dwNumberOfProcessors
                       : 0;
  wchar_t value[200];swprintf_s(value,L"%.1f%%",percent);cpuValue=lastSample?value:L"—";
  swprintf_s(value,L"%.1f MiB",ram);ramValue=value;gpuValue=gpu;
  if(measuredSource!=source){measuredSource=source;samples=0;previousPlaying=false;}
  bool playing=ready && !paused && !covered && !batteryOverride && !parked;
  static ULONG64 lastProcessCycles=0,lastLibraryCycles=0;
  countLibraryCycles();
  ULONG64 processCycles=0;QueryProcessCycleTime(GetCurrentProcess(),&processCycles);
  double share=lastSample && processCycles>lastProcessCycles?
    std::min(1.,double(libraryCycles-lastLibraryCycles)/double(processCycles-lastProcessCycles)):0;
  lastProcessCycles=processCycles;lastLibraryCycles=libraryCycles;
  if(libraryExtraRAM<0 && now-libraryOpenedAt>=3000)libraryExtraRAM=std::max(0.,ram-closedRAM);
  // A video converting for the Library would count as the wallpaper's CPU, so the last estimate stays.
  bool converting=activeImport && activeImport->copy;
  withoutWindow(lastSample && !converting?percent*(1-share):-1,libraryExtraRAM<0?closedRAM:ram-libraryExtraRAM,video);
  if(lastSample && now-lastSample<2500 && playing && previousPlaying && frames!=previousFrames){
    ++samples;
    playingCPU+=(percent-playingCPU)/std::min(samples,10u);
    playingRAM+=(ram-playingRAM)/std::min(samples,10u);
  }
  if(source.empty())savingsText.clear();
  else if(playing)savingsText=samples?L"Playing now. Pause it or cover the desktop to compare.":L"Measuring playback…";
  else if(!samples)savingsText=L"Play this wallpaper on a visible desktop to measure a baseline.";
  else if(paused && (applyingPause || pauseFading || playerOpen()))savingsText=L"Pausing…";
  else if(!previousPlaying && lastSample){
    double ramSaved=playingRAM-ram,cpuSaved=playingCPU-percent;
    swprintf_s(value,L"%s: %.0f MiB %s RAM and %.1f%% %s CPU than while playing",
               batteryOverride?L"Energy Saver":paused?L"Paused":L"Desktop covered",
               std::fabs(ramSaved),ramSaved>=0?L"less":L"more",std::fabs(cpuSaved),cpuSaved>=0?L"less":L"more");
    savingsText=value;
  }
  previousPlaying=playing;previousFrames=frames;
  lastCPU = cpu;
  lastSample = now;
}
// The tile being clicked onto the desktop, for the moment between its selection and its activation.
fs::path clickedSource;
const wchar_t *actionCaption(){
  int i=selectedIndex();
  if(i>=0 && !clickedSource.empty() && !_wcsicmp(libraryFiles[i].c_str(),clickedSource.c_str()))return L"Pause";
  bool active=i>=0 && !_wcsicmp(libraryFiles[i].c_str(),source.c_str());
  return active?(paused||batteryOverride?L"Resume":L"Pause"):L"Set wallpaper";
}
void updateActionLabel(){
  int i=selectedIndex();
  HWND button=GetDlgItem(libraryWindow,102);
  wchar_t current[64]{};GetWindowText(button,current,64);
  const wchar_t *next=actionCaption();
  if(wcscmp(current,next)){
    // A new label paints at once, at the old width; hold that paint until the buttons have moved.
    HWND remove=GetDlgItem(libraryWindow,109);
    RECT vacated{},box;
    // Only shown buttons: turning redraw back on also makes a window visible.
    std::vector<HWND> held;
    for(HWND b:{button,remove})if(GetWindowLongPtr(b,GWL_STYLE)&WS_VISIBLE)held.push_back(b);
    for(HWND b:held){GetWindowRect(b,&box);MapWindowPoints(nullptr,libraryWindow,(POINT*)&box,2);UnionRect(&vacated,&vacated,&box);}
    for(HWND b:held)SendMessage(b,WM_SETREDRAW,FALSE,0);
    SetWindowText(button,next);
    RECT client;GetClientRect(libraryWindow,&client);
    SendMessage(libraryWindow,WM_SIZE,SIZE_RESTORED,MAKELPARAM(client.right,client.bottom));
    for(HWND b:held){SendMessage(b,WM_SETREDRAW,TRUE,0);RedrawWindow(b,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);}
    // Hidden while redraw was off, the buttons moved without uncovering their old place: repaint it now, not at the next idle paint.
    RedrawWindow(libraryWindow,&vacated,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);
  }
  bool enabled=!batteryOverride && !applyingPause && i>=0;
  if(!!IsWindowEnabled(button)!=enabled)EnableWindow(button,enabled);
  HWND remove=GetDlgItem(libraryWindow,109);
  if(!!IsWindowEnabled(remove)!=(i>=0))EnableWindow(remove,i>=0);
}
void applySide(int wanted,bool full);
// The Settings page scrolls below the back button; rows passing under it are clipped, not drawn over it.
// Test hook: LITELY_TEST_RUN_KEY points Start with Windows at another key, so tests leave the real one alone.
std::wstring runKey(){
  wchar_t key[260];
  return GetEnvironmentVariableW(L"LITELY_TEST_RUN_KEY",key,260)?key:L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
}
// Task Manager's Startup apps can switch the entry off without removing it; an odd first byte means off.
const wchar_t *startupApproved=L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
bool startsWithWindows(){
  if(RegGetValueW(HKEY_CURRENT_USER,runKey().c_str(),L"Litely",RRF_RT_REG_SZ,nullptr,nullptr,nullptr))return false;
  BYTE state[12]{};DWORD size=sizeof state;
  return RegGetValueW(HKEY_CURRENT_USER,startupApproved,L"Litely",RRF_RT_REG_BINARY,nullptr,state,&size) || !(state[0]&1);
}
bool setStartWithWindows(bool on){
  HKEY key;
  if(RegCreateKeyExW(HKEY_CURRENT_USER,runKey().c_str(),0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr))return false;
  LSTATUS result;
  if(on){
    wchar_t exe[32768];GetModuleFileName(nullptr,exe,32768);
    std::wstring command=L"\""+std::wstring(exe)+L"\" --startup";
    result=RegSetValueExW(key,L"Litely",0,REG_SZ,(const BYTE*)command.c_str(),DWORD((command.size()+1)*sizeof(wchar_t)));
    if(!GetEnvironmentVariableW(L"LITELY_TEST_RUN_KEY",nullptr,0))RegDeleteKeyValueW(HKEY_CURRENT_USER,startupApproved,L"Litely");
  }else{
    result=RegDeleteValueW(key,L"Litely");
    if(result==ERROR_FILE_NOT_FOUND)result=ERROR_SUCCESS;
  }
  RegCloseKey(key);
  return result==ERROR_SUCCESS;
}
void saveUpdateSetting(const wchar_t *key,const std::wstring &value){
  WritePrivateProfileStringW(L"update",key,value.c_str(),(folder/L"settings.ini").c_str());
}
void refreshUpdateUi(){
  if(!libraryWindow)return;
  RECT client;GetClientRect(libraryWindow,&client);
  SendMessage(libraryWindow,WM_SIZE,SIZE_RESTORED,MAKELPARAM(client.right,client.bottom));
}
std::wstring checkedAgo(){
  auto minutes=(_time64(nullptr)-updates.checkedAt)/60;
  auto count=[](long long n,const wchar_t *unit){return std::to_wstring(n)+L" "+unit+(n==1?L"":L"s")+L" ago";};
  return minutes<1?L"just now":minutes<60?count(minutes,L"minute"):minutes<1440?count(minutes/60,L"hour"):count(minutes/1440,L"day");
}
int measureText(const std::wstring &text,int size,int weight);
int textHeight(const std::wstring &text,int size,int span){
  HDC measure=CreateCompatibleDC(nullptr);auto old=SelectObject(measure,cachedFont(size,FW_NORMAL,textFace()));
  RECT box{0,0,px(span),0};DrawText(measure,text.c_str(),-1,&box,DT_CALCRECT|DT_WORDBREAK|DT_NOPREFIX);
  SelectObject(measure,old);DeleteDC(measure);return MulDiv(box.bottom,96,libraryDpi)+1;
}
const wchar_t *choiceDescription(int id);
// Settings rows grow with their wrapped description, and everything below them moves down.
struct SettingsLayout{std::map<int,int> top,tall;int heading[5]{},card=0,cardTall=74,bottom=0;};
SettingsLayout settingsRows;
// Settings' Updates row: the version, a status line under it, and one action that follows the state.
struct UpdateCard{RECT card,action,link;std::wstring status;COLORREF tint;const wchar_t *label;bool primary,enabled;};
UpdateCard updateCard(int cw,int scrolled){
  UpdateCard c{};
  c.card={sideWidth+28,settingsRows.card-scrolled,cw-28,settingsRows.card+settingsRows.cardTall-scrolled};
  c.tint=cMuted;c.label=L"Check now";c.enabled=!updates.checking;
  auto step=updates.step;
  if(step==UpdateFound){
    c.status=L"Version "+versionText(updates.found.version)+L" is available";c.tint=cAccent;
    c.label=canInstall()?L"Update":L"Download";c.primary=true;c.enabled=true;
  }else if(step==UpdateDownloading || step==UpdateInstalling){
    c.status=step==UpdateInstalling?L"Installing the update…":L"Downloading the update…";c.label=L"Update";c.primary=true;c.enabled=false;
  }else if(step==UpdateFailed){
    c.status=updates.problem;c.tint=RGB(255,181,156);c.label=L"Try again";c.enabled=true;
  }else if(updates.checking)c.status=L"Checking for updates…";
  else if(updates.checkFailed){c.status=L"Couldn't check for updates. Check your connection.";c.tint=RGB(255,181,156);c.label=L"Try again";}
  else if(!updates.checkedAt)c.status=L"Not checked yet";
  else c.status=(updates.upToDate?L"Up to date · checked ":L"Checked ")+checkedAgo();
  int span=measureText(c.label,14,c.primary?FW_SEMIBOLD:FW_NORMAL)+24,link=measureText(L"Litely on GitHub",14,FW_NORMAL)+24;
  int middle=(c.card.top+c.card.bottom)/2;
  c.action={c.card.right-16-span,middle-16,c.card.right-16,middle+16};
  c.link={c.action.left-8-link,middle-16,c.action.left-8,middle+16};
  return c;
}
void layoutSettings(int cw){
  constexpr int sections[5][3]={{103,104,121},{105,111,0},{112,113,0},{114,0,0},{115,0,0}};
  SettingsLayout l;int y=176;
  for(int s=0;s<5;s++){
    if(s)y+=32;
    l.heading[s]=y;y+=28;
    for(int id:sections[s])if(id){
      if(id==121){l.top[id]=y;l.tall[id]=96;y+=100;continue;}
      int text=id==113?28:std::max(20,textHeight(choiceDescription(id),14,cw-sideWidth-104));
      l.top[id]=y;l.tall[id]=36+text+14;y+=l.tall[id]+4;
    }
    y-=4;
  }
  l.card=y+16;
  settingsRows=l;
  // The status wraps under a narrow window, and the card grows to fit it.
  auto card=updateCard(cw,0);
  int status=std::max(20,textHeight(card.status,14,card.link.left-12-(card.card.left+16)));
  settingsRows.cardTall=16+20+2+status+16;
  settingsRows.bottom=settingsRows.card+settingsRows.cardTall+32;
}
HANDLE installerProcess=nullptr;
bool whatsNewPending=false;
fs::path whatsNewFile(){return folder/L"whats-new.txt";}
void installUpdate(){
  auto setup=updateFolder()/L"Litely-Update.exe";
  // Remembered so the relaunched Litely can say what changed, once it is running the new version.
  saveUpdateSetting(L"installing",versionText(updates.found.version));
  {std::ofstream notes(whatsNewFile(),std::ios::binary);notes<<updates.found.notes;}
  bool startup=!RegGetValueW(HKEY_CURRENT_USER,runKey().c_str(),L"Litely",RRF_RT_REG_SZ,nullptr,nullptr,nullptr);
  std::wstring line=L"\""+setup.wstring()+L"\" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /RELAUNCH="+std::wstring(libraryWindow?L"library":L"1")+L" /WAITPID="+
                    std::to_wstring(GetCurrentProcessId())+L" /MERGETASKS=\""+(startup?L"startup":L"!startup")+L"\"";
  STARTUPINFOW start{sizeof start};PROCESS_INFORMATION child{};
  if(!CreateProcessW(setup.c_str(),line.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&start,&child)){
    updates.step=UpdateFailed;updates.problem=L"Couldn't start the installer.";refreshUpdateUi();return;
  }
  CloseHandle(child.hThread);
  // The installer closes Litely when it is ready to replace it; until then Litely keeps playing and watches it.
  installerProcess=child.hProcess;
  SetTimer(controller,InstallWatch,1000,nullptr);
}
// An installer that ends while Litely still runs never got as far as replacing it.
void watchInstaller(){
  if(!installerProcess || WaitForSingleObject(installerProcess,0)!=WAIT_OBJECT_0)return;
  KillTimer(controller,InstallWatch);
  CloseHandle(installerProcess);installerProcess=nullptr;
  updates.step=UpdateFailed;updates.problem=L"The update didn't install.";
  refreshUpdateUi();
}
void updatePrimary(){
  if(updates.step!=UpdateFound && updates.step!=UpdateFailed)return;
  if(!canInstall()){ShellExecuteW(nullptr,L"open",updates.found.page.c_str(),nullptr,nullptr,SW_SHOWNORMAL);return;}
  downloadUpdate();refreshUpdateUi();
}
void updateMessage(WPARAM kind,LPARAM value){
  if(kind==UpdateProgress){
    updates.percent=int(value);
    if(libraryWindow){RECT header;GetClientRect(libraryWindow,&header);header.bottom=px(64);InvalidateRect(libraryWindow,&header,FALSE);}
    return;
  }
  if(kind==UpdateChecked){
    std::unique_ptr<UpdateCheck> check(reinterpret_cast<UpdateCheck*>(value));
    updates.checking=false;
    updates.checkFailed=FAILED(check->result);
    if(SUCCEEDED(check->result)){
      updates.checked=true;
      bool newer=check->info.version>ownVersion();
      updates.checkedAt=_time64(nullptr);updates.upToDate=!newer;
      saveUpdateSetting(L"checkedAt",std::to_wstring(updates.checkedAt));
      saveUpdateSetting(L"newest",newer?versionText(check->info.version):L"");
      if(updates.step==UpdateIdle || updates.step==UpdateFound || updates.step==UpdateFailed){
        updates.found=check->info;
        updates.step=newer?UpdateFound:UpdateIdle;
      }
    }
  }else if(kind==UpdateDownloaded){
    HRESULT result=HRESULT(value);
    if(result==E_ABORT)updates.step=UpdateFound;
    else if(FAILED(result)){
      updates.step=UpdateFailed;
      updates.problem=result==NTE_BAD_SIGNATURE?L"The download didn't pass its check.":L"Couldn't download the update.";
    }else{
      // A fast download would only flash: the full bar shows briefly, then "Installing" before Litely closes.
      updates.percent=100;refreshUpdateUi();
      SetTimer(controller,InstallStart,500,nullptr);return;
    }
  }
  refreshUpdateUi();
}
// A minute after start, then hourly: checks once a day, or sooner while a found update is waiting.
void updateTick(){
  SetTimer(controller,UpdateTick,3600000,nullptr);
  auto file=(folder/L"settings.ini").wstring();
  wchar_t at[32]{},newest[32]{};
  GetPrivateProfileStringW(L"update",L"checkedAt",L"0",at,32,file.c_str());
  GetPrivateProfileStringW(L"update",L"newest",L"",newest,32,file.c_str());
  std::string waitingText;for(wchar_t *c=newest;*c;c++)waitingText+=char(*c);
  Version waiting{};
  bool pending=parseVersion(waitingText,waiting) && waiting>ownVersion();
  if(updates.enabled && (pending || updateTesting || _time64(nullptr)-_wtoi64(at)>=86400))checkForUpdate();
}
void startUpdates(){
  auto file=(folder/L"settings.ini").wstring();
  updates.enabled=GetPrivateProfileIntW(L"update",L"check",1,file.c_str())!=0;
  wchar_t at[32]{},newest[32]{};
  GetPrivateProfileStringW(L"update",L"checkedAt",L"0",at,32,file.c_str());
  GetPrivateProfileStringW(L"update",L"newest",L"",newest,32,file.c_str());
  Version waiting{};std::string newestText;
  for(wchar_t c:std::wstring(newest))newestText+=char(c);
  updates.checkedAt=_wtoi64(at);updates.upToDate=!*newest || (parseVersion(newestText,waiting) && !(waiting>ownVersion()));
  wchar_t installing[32]{};
  GetPrivateProfileStringW(L"update",L"installing",L"",installing,32,file.c_str());
  std::error_code ignored;fs::remove_all(updateFolder(),ignored);
  if(*installing){
    saveUpdateSetting(L"installing",L"");
    whatsNewPending=installing==versionText(ownVersion());
    if(!whatsNewPending)fs::remove(whatsNewFile(),ignored);
  }
  SetTimer(controller,UpdateTick,updateTesting?1000:60000,nullptr);
}
int measureText(const std::wstring &text,int size,int weight){
  HDC measure=CreateCompatibleDC(nullptr);
  int span=paintText(measure,text,{0,0,0,0},size,0,weight,DT_CALCRECT|DT_SINGLELINE);
  DeleteDC(measure);return span;
}
// After an update: the release notes, as headings, bullets and paragraphs, up to the download section.
struct NoteLine{int kind;std::wstring text;};
std::vector<NoteLine> whatsNew;
std::vector<NoteLine> readNotes(const std::string &markdown){
  std::vector<NoteLine> lines;
  std::istringstream in(markdown);std::string raw;
  while(std::getline(in,raw)){
    if(!raw.empty() && raw.back()=='\r')raw.pop_back();
    std::wstring line(MultiByteToWideChar(CP_UTF8,0,raw.data(),(int)raw.size(),nullptr,0),L'\0');
    MultiByteToWideChar(CP_UTF8,0,raw.data(),(int)raw.size(),line.data(),(int)line.size());
    size_t first=line.find_first_not_of(L" \t");
    if(first==std::wstring::npos){if(!lines.empty() && lines.back().kind!=3)lines.push_back({3,L""});continue;}
    line=line.substr(first);
    if(!line.compare(0,3,L"```"))break;
    int kind=0;
    if(line[0]==L'#'){
      size_t text=line.find_first_not_of(L"# ");
      if(text==std::wstring::npos)continue;
      kind=1;line=line.substr(text);
    }
    else if(line.size()>1 && (line[0]==L'-' || line[0]==L'*') && line[1]==L' '){kind=2;line=line.substr(2);}
    if(kind==1 && (!_wcsnicmp(line.c_str(),L"Download",8) || !_wcsnicmp(line.c_str(),L"Checksum",8)))break;
    // In the app each item is its bold lead-in, or else its first sentence; the details stay on GitHub.
    if(kind!=1){
      size_t end=line.compare(0,2,L"**")?std::wstring::npos:line.find(L"**",2);
      if(end!=std::wstring::npos)line=line.substr(2,end-2);
      else if(size_t stop=line.find(L". ");stop!=std::wstring::npos)line=line.substr(0,stop+1);
      while(kind==2 && !line.empty() && wcschr(L".,:;",line.back()))line.pop_back();
    }
    static const std::wregex link(LR"(\[([^\]]*)\]\([^)]*\))"),marks(LR"(\*\*|__|`)");
    line=std::regex_replace(std::regex_replace(line,link,L"$1"),marks,L"");
    lines.push_back({kind,line});
  }
  while(!lines.empty() && lines.back().kind==3)lines.pop_back();
  return lines;
}
constexpr int whatsNewWide=460,whatsNewMost=340,bannerTall=150,notesTop=16+bannerTall+16;
std::unique_ptr<Gdiplus::Bitmap> whatsNewArt;
double notesScroll=0,notesTarget=0;int notesTall=0;bool notesBarHot=false,notesDragging=false;int notesGrab=0;Clock::time_point notesTick;
// Draws, or with dc null measures, all the notes; scrolled by notesScroll and clipped to top..limit when drawing.
int paintNotes(HDC dc,int top,int limit){
  int y=top-(dc?(int)std::lround(notesScroll):0);
  int saved=dc?SaveDC(dc):0;
  if(dc)IntersectClipRect(dc,0,px(top),px(whatsNewWide),px(limit));
  HDC measure=CreateCompatibleDC(nullptr);
  for(auto &line:whatsNew){
    if(line.kind==3){y+=6;continue;}
    int indent=line.kind==2?16:0,size=14,weight=line.kind==1?FW_SEMIBOLD:FW_NORMAL;
    if(line.kind==1 && y>top)y+=8;
    RECT box{28+indent,y,whatsNewWide-28,y};
    {DeviceDC devicePixels(measure);auto old=SelectObject(measure,cachedFont(size,weight,textFace()));
     RECT pixels{0,0,px(box.right-box.left),0};DrawText(measure,line.text.c_str(),-1,&pixels,DT_CALCRECT|DT_WORDBREAK|DT_NOPREFIX);
     box.bottom=y+dip(pixels.bottom)+1;SelectObject(measure,old);}
    if(dc && box.bottom>top && y<limit){
      if(line.kind==2)fillRound(dc,{30,y+8,35,y+13},cAccent,2.5f);
      paintText(dc,line.text,box,size,line.kind==1?cText:line.kind==2?cSoft:cMuted,weight,DT_LEFT|DT_WORDBREAK);
    }
    y=box.bottom+(line.kind==1?2:6);
  }
  DeleteDC(measure);
  if(dc)RestoreDC(dc,saved);
  return y-top+(dc?(int)std::lround(notesScroll):0);
}
int notesLimit(){return std::max(0,notesTall-whatsNewMost);}
// The notes' scroll bar in layout units, as in Settings: a thin thumb that widens under the pointer.
RECT notesThumb(){
  int limit=notesLimit();
  if(!limit)return {};
  int view=whatsNewMost,tall=std::max(28,view*view/(view+limit)),top=notesTop+(int)((view-tall)*notesScroll/limit);
  return {whatsNewWide-14,top,whatsNewWide-2,top+tall};
}
// The current wallpaper as a banner, as in the Library's preview, with the new version over it.
void paintWhatsNew(HWND,HDC dc){
  RECT banner{16,16,whatsNewWide-16,16+bannerTall};
  if(whatsNewArt){drawCover(dc,whatsNewArt.get(),banner);shadePreview(dc,{banner.left,banner.bottom-110,banner.right,banner.bottom});}
  else fillRound(dc,banner,cRaised,8);
  roundCorners(dc,banner,8,cWindow);
  paintText(dc,L"Updated just now",{banner.left+16,banner.bottom-68,banner.right-16,banner.bottom-48},14,RGB(227,222,233));
  paintText(dc,L"Litely "+versionText(ownVersion()),{banner.left+16,banner.bottom-48,banner.right-16,banner.bottom-12},28,cText,FW_SEMIBOLD);
  if(whatsNew.empty())paintText(dc,L"See what changed in this version on GitHub.",{28,notesTop,whatsNewWide-28,notesTop+20},14,cMuted);
  else paintNotes(dc,notesTop,notesTop+whatsNewMost);
  // Lines scrolled past an edge fade out instead of being sliced.
  auto fade=[&](int edge,int toward,bool shown){
    if(!shown)return;
    Gdiplus::Graphics g(dc);Gdiplus::Color solid;solid.SetFromCOLORREF(cWindow);Gdiplus::Color clear(0,solid.GetR(),solid.GetG(),solid.GetB());
    Gdiplus::LinearGradientBrush brush(Gdiplus::Point(0,px(edge)),Gdiplus::Point(0,px(toward)),solid,clear);
    g.FillRectangle(&brush,0,px(std::min(edge,toward)),px(whatsNewWide-16),px(std::abs(toward-edge)));
  };
  fade(notesTop,notesTop+16,notesScroll>.5);
  fade(notesTop+whatsNewMost,notesTop+whatsNewMost-16,notesScroll<notesLimit()-.5);
  if(RECT thumb=notesThumb();thumb.bottom>thumb.top){
    bool wide=notesBarHot || notesDragging;
    fillRound(dc,{whatsNewWide-(wide?11:10),thumb.top+2,whatsNewWide-(wide?5:6),thumb.bottom-2},wide?cEdge:cLine,wide?3.f:2.f);
  }
}
void scrollNotes(HWND w,double target){
  notesTarget=std::clamp(target,0.,(double)notesLimit());
  notesTick=Clock::now();
  SetTimer(w,1,USER_TIMER_MINIMUM,nullptr);
}
void showNotesScroll(HWND w){
  RECT area{0,px(notesTop),px(whatsNewWide),px(notesTop+whatsNewMost)};
  InvalidateRect(w,&area,FALSE);
}
int whatsNewFooter=0;
void paintWhatsNewDialog(HWND w,HDC dc){
  paintWhatsNew(w,dc);
  UiDC mapping(dc);
  panel(dc,{0,whatsNewFooter,whatsNewWide,whatsNewFooter+1},cRaised);
}
INT_PTR CALLBACK whatsNewProc(HWND w,UINT m,WPARAM a,LPARAM b){
  if(m==WM_INITDIALOG){
    DpiScope scale(GetDpiForWindow(w));
    notesScroll=notesTarget=0;notesBarHot=notesDragging=false;
    notesTall=whatsNew.empty()?0:paintNotes(nullptr,notesTop,notesTop+whatsNewMost);
    int notes=whatsNew.empty()?20:std::min(notesTall,whatsNewMost);
    whatsNewFooter=notesTop+notes+14;
    int tall=whatsNewFooter+16+32+20,link=measureText(L"Full notes on GitHub",14,FW_NORMAL)+24;
    sizeDialog(w,whatsNewWide,tall);
    placeDip(w,IDOK,whatsNewWide-24-96,whatsNewFooter+16,96,32);placeDip(w,321,16,whatsNewFooter+16,link,32);
    std::error_code ignored;
    if(!source.empty() && fs::exists(artworkPath(source),ignored))whatsNewArt=readArtwork(artworkPath(source));
  }
  if(auto result=dialogTheme(w,m,a,b,paintWhatsNewDialog))return result;
  if(m==WM_INITDIALOG){SetFocus(GetDlgItem(w,IDOK));return FALSE;}
  if(m==WM_COMMAND && LOWORD(a)==321){
    std::wstring page=repoPage+std::wstring(L"/releases/tag/v")+versionText(ownVersion());
    ShellExecuteW(nullptr,L"open",page.c_str(),nullptr,nullptr,SW_SHOWNORMAL);return TRUE;
  }
  if(m==WM_COMMAND && (LOWORD(a)==IDOK || LOWORD(a)==IDCANCEL)){EndDialog(w,IDOK);return TRUE;}
  if(m==WM_MOUSEWHEEL && notesLimit()){scrollNotes(w,notesTarget-GET_WHEEL_DELTA_WPARAM(a)*48./WHEEL_DELTA);return TRUE;}
  if(m==WM_TIMER && a==1){
    DpiScope scale(GetDpiForWindow(w));
    // Eases toward the target by elapsed time, so uneven timer ticks don't show.
    auto now=Clock::now();double seconds=std::chrono::duration<double>(now-notesTick).count();notesTick=now;
    notesScroll+=(notesTarget-notesScroll)*(1-std::exp(-seconds/.06));
    if(std::abs(notesTarget-notesScroll)<.5){notesScroll=notesTarget;KillTimer(w,1);}
    showNotesScroll(w);return TRUE;
  }
  if(m==WM_MOUSEMOVE || m==WM_LBUTTONDOWN || m==WM_LBUTTONUP || m==WM_MOUSELEAVE){
    DpiScope scale(GetDpiForWindow(w));
    POINT at{dip(GET_X_LPARAM(b)),dip(GET_Y_LPARAM(b))};RECT thumb=notesThumb();
    bool over=m!=WM_MOUSELEAVE && thumb.bottom>thumb.top && at.x>=whatsNewWide-14 && at.y>=notesTop && at.y<notesTop+whatsNewMost;
    if(m==WM_LBUTTONDOWN && over){
      // Pressing beside the thumb centres it there; dragging keeps the grab point under the pointer.
      notesGrab=PtInRect(&thumb,at)?at.y-thumb.top:(thumb.bottom-thumb.top)/2;
      notesDragging=true;SetCapture(w);
    }
    if(notesDragging && (m==WM_MOUSEMOVE || m==WM_LBUTTONDOWN)){
      int tall=thumb.bottom-thumb.top;
      notesScroll=notesTarget=std::clamp((at.y-notesGrab-notesTop)*(double)notesLimit()/std::max(1,whatsNewMost-tall),0.,(double)notesLimit());
      KillTimer(w,1);
    }
    if(m==WM_LBUTTONUP && notesDragging){notesDragging=false;ReleaseCapture();}
    if(m==WM_MOUSEMOVE){TRACKMOUSEEVENT track{sizeof track,TME_LEAVE,w};TrackMouseEvent(&track);}
    if(over!=notesBarHot || notesDragging || m==WM_LBUTTONUP){notesBarHot=over;showNotesScroll(w);}
    return FALSE;
  }
  if(m==WM_DESTROY)whatsNewArt.reset();
  return FALSE;
}
constexpr UINT ShowWhatsNew=WM_APP+31;
constexpr UINT_PTR OptimizeAfterUpdate=9;

struct LibraryOptimization {
  struct Item { fs::path video,copy; };
  std::vector<Item> candidates;
  std::vector<fs::path> pending;
  Transcode job;
  HelperConversion helper;
  size_t next=0,added=0;
  bool converting=false,complete=false;
};
std::unique_ptr<LibraryOptimization> scan;

fs::path optimizationTarget(const fs::path &video){
  std::error_code error;
  if(isPlaybackCopy(video) || lowestCopy(video) || PathIsNetworkPathW(video.c_str()) ||
     !fs::is_regular_file(video,error))return {};
  try{
    auto path=copyDirectory(video)/(video.stem().wstring()+L"-original-lowmem.mp4");
    if(fs::exists(path,error) || error || fs::exists(path.wstring()+L".part",error) || error)return {};
    return path;
  }catch(const fs::filesystem_error &){return {};}
}
void stopLibraryScan(HWND w){
  KillTimer(w,OptimizeAfterUpdate);
  if(scan && scan->helper.process){
    TerminateProcess(scan->helper.process,1);
    helperStop(scan->helper,scan->job,true);
  }
  scan.reset();
}
void paintOptimization(HWND w,HDC dc){
  auto &batch=*reinterpret_cast<LibraryOptimization*>(GetWindowLongPtr(w,DWLP_USER));
  auto count=std::to_wstring(batch.candidates.size());
  std::wstring title=batch.candidates.size()==1?L"1 wallpaper can use less GPU memory":count+L" wallpapers can use less GPU memory";
  std::wstring detail=L"Add Lowest memory copies to your Library. Your originals and current playback stay unchanged. Copies use extra disk space and may soften fine detail. Select a copy to use it.";
  if(batch.complete){
    title=std::to_wstring(batch.added)+L" of "+count+L" added to your Library";
    detail=batch.added?L"Select a Lowest memory copy to use it. Your original wallpapers are still available.":L"Your Library is unchanged.";
    if(batch.added<batch.next)detail+=L" Files that could not be converted or verified were skipped.";
  }else if(batch.converting && batch.helper.shared){
    title=L"Optimizing "+std::to_wstring(batch.next)+L" of "+count;
    auto progress=batch.helper.shared->percent;
    detail=displayName(batch.job.source)+(progress>=0?L"  ·  "+std::to_wstring(progress)+L"%":L"");
  }
  paintText(dc,title,{24,16,436,48},18,cText,FW_SEMIBOLD);
  paintText(dc,detail,{24,56,436,144},14,cMuted,FW_NORMAL,DT_LEFT|DT_WORDBREAK|DT_END_ELLIPSIS);
}
void nextOptimization(HWND w,LibraryOptimization &batch){
  while(batch.next<batch.candidates.size()){
    auto &item=batch.candidates[batch.next++];
    if(optimizationTarget(item.video)!=item.copy)continue;
    batch.job.source=item.video;
    batch.job.destination=item.copy;
    batch.job.lowest=batch.job.verifySavings=true;
    if(helperStart(batch.helper,batch.job)){
      InvalidateRect(w,nullptr,FALSE);
      return;
    }
  }
  KillTimer(w,1);
  batch.converting=false;
  batch.complete=true;
  ShowWindow(GetDlgItem(w,IDCANCEL),SW_HIDE);
  SetDlgItemText(w,IDOK,L"Done");
  EnableWindow(GetDlgItem(w,IDOK),TRUE);
  SetFocus(GetDlgItem(w,IDOK));
  SetWindowText(w,L"Optimization complete");
  InvalidateRect(w,nullptr,FALSE);
}
INT_PTR CALLBACK optimizeProc(HWND w,UINT m,WPARAM a,LPARAM b){
  if(m==WM_INITDIALOG){
    SetWindowLongPtr(w,DWLP_USER,b);
    DpiScope scale(GetDpiForWindow(w));
    sizeDialog(w,460,204);
    placeDip(w,IDCANCEL,176,148,120,32);
    placeDip(w,IDOK,304,148,132,32);
    SetDlgItemText(w,IDOK,reinterpret_cast<LibraryOptimization*>(b)->candidates.size()==1?L"Optimize now":L"Optimize all");
  }
  auto batch=reinterpret_cast<LibraryOptimization*>(GetWindowLongPtr(w,DWLP_USER));
  if(!batch)return FALSE;
  if(auto result=dialogTheme(w,m,a,b,paintOptimization))return result;
  if(m==WM_INITDIALOG){SetFocus(GetDlgItem(w,IDCANCEL));return FALSE;}
  if(m==WM_CLOSE || (m==WM_COMMAND && LOWORD(a)==IDCANCEL)){
    EndDialog(w,IDCANCEL);return TRUE;
  }
  if(m==WM_DESTROY && batch->helper.process){
    if(!helperStop(batch->helper,batch->job,true))
      DeleteFileW(batch->job.destination.c_str());
    DeleteFileW((batch->job.destination.wstring()+L".part").c_str());
  }
  if(m==WM_COMMAND && LOWORD(a)==IDOK && !batch->converting){
    if(batch->complete){EndDialog(w,IDOK);return TRUE;}
    EnableWindow(GetDlgItem(w,IDOK),FALSE);
    SetDlgItemText(w,IDCANCEL,L"Stop");
    batch->converting=true;
    SetTimer(w,1,200,nullptr);
    nextOptimization(w,*batch);
    return TRUE;
  }
  if(m==WM_TIMER && a==1 && batch->helper.process){
    if(WaitForSingleObject(batch->helper.process,0)==WAIT_OBJECT_0){
      auto &job=batch->job;
      if(!helperStop(batch->helper,job,false)){
        auto size=libraryFiles.size();
        try{
          auto key=posterPath(job.destination).stem().wstring();
          auto name=displayName(job.source)+L" (Lowest memory)";
          addLibrary(job.destination);
          // The Library can repaint behind the progress dialog before fillList runs.
          rowImages.resize(libraryFiles.size());
          videoDetails.resize(libraryFiles.size());
          saveLibrary();
          WritePrivateProfileString(L"names",key.c_str(),name.c_str(),namesFile().c_str());
          ++batch->added;
        }catch(...){
          libraryFiles.resize(size);
          rowImages.resize(size);
          videoDetails.resize(size);
          DeleteFileW(job.destination.c_str());
        }
      }
      nextOptimization(w,*batch);
    }else InvalidateRect(w,nullptr,FALSE);
    return TRUE;
  }
  return FALSE;
}
void scanLibrary(HWND owner){
  if(!scan)return;
  auto &s=*scan;
  if(s.helper.process){
    if(WaitForSingleObject(s.helper.process,0)!=WAIT_OBJECT_0)return;
    if(!helperStop(s.helper,s.job,false))s.candidates.push_back({s.job.source,s.job.destination});
  }
  while(!s.pending.empty()){
    auto video=s.pending.back();
    s.pending.pop_back();
    auto path=optimizationTarget(video);
    if(path.empty())continue;
    s.job.source=video;
    s.job.destination=path;
    if(helperStart(s.helper,s.job,true))return;
  }
  if(!IsWindowEnabled(owner))return;
  KillTimer(owner,OptimizeAfterUpdate);
  auto batch=std::move(scan);
  auto &items=batch->candidates;
  items.erase(std::remove_if(items.begin(),items.end(),[](const auto &item){
    return std::find(libraryFiles.begin(),libraryFiles.end(),item.video)==libraryFiles.end() ||
           optimizationTarget(item.video)!=item.copy;
  }),items.end());
  if(items.empty())return;
  DialogBoxParam(instance,MAKEINTRESOURCE(330),owner,optimizeProc,(LPARAM)batch.get());
  if(batch->added && IsWindow(owner))fillList();
}
void showWhatsNew(HWND owner){
  if(!whatsNewPending)return;
  whatsNewPending=false;
  std::ifstream in(whatsNewFile(),std::ios::binary);
  std::string markdown((std::istreambuf_iterator<char>(in)),{});in.close();
  std::error_code ignored;fs::remove(whatsNewFile(),ignored);
  whatsNew=readNotes(markdown);
  DialogBoxParam(instance,MAKEINTRESOURCE(320),owner,whatsNewProc,0);
  whatsNew.clear();
  wchar_t from[32]{};
  GetPrivateProfileStringW(L"update",L"from",L"",from,32,(folder/L"settings.ini").c_str());
  std::string fromText;for(wchar_t *c=from;*c;c++)fromText+=char(*c);
  Version before{};
  if(!parseVersion(fromText,before) || !(Version{1,2,0,0}>before) || !IsWindow(owner) || libraryFiles.empty() ||
     GetEnvironmentVariableW(L"LITELY_PIPELINE",nullptr,0))return;
  scan=std::make_unique<LibraryOptimization>();
  scan->pending.assign(libraryFiles.rbegin(),libraryFiles.rend());
  SetTimer(owner,OptimizeAfterUpdate,150,nullptr);
}
// The update banner at the right of the Library's top bar, in layout units; its buttons are child windows.
struct Banner{bool shown=false;RECT pill{},icon{},text{},bar{},primary{},link{},cancel{};std::wstring label;const wchar_t *glyph=L"",*action=nullptr;COLORREF tint=0;};
Banner banner(int cw){
  Banner b;
  auto step=updates.step;
  if(step==UpdateIdle)return b;
  b.shown=true;
  auto version=versionText(updates.found.version);
  b.action=step==UpdateFound?(canInstall()?L"Update":L"Download"):step==UpdateFailed?L"Try again":nullptr;
  b.label=step==UpdateFound?L"Litely "+version+L" is available":
          step==UpdateDownloading?(updates.percent>=0?L"Downloading update…  "+std::to_wstring(updates.percent)+L"%":L"Downloading update…"):
          step==UpdateInstalling?L"Installing Litely "+version+L". It will reopen in a moment.":updates.problem;
  b.glyph=step==UpdateFailed?L"\uE783":step==UpdateInstalling?L"\uE895":L"\uE896";
  b.tint=step==UpdateFailed?RGB(255,181,156):cAccent;
  int x=cw-28-4;
  if(b.action){int span=measureText(b.action,14,FW_SEMIBOLD)+24;b.primary={x-span,16,x,48};x-=span+8;}
  if(step==UpdateDownloading){b.cancel={x-76,16,x,48};x-=76+12;}
  if(step==UpdateFound){int span=measureText(L"What's new",14,FW_NORMAL)+24;b.link={x-span,16,x,48};x-=span+4;}
  if(step==UpdateInstalling)x-=9;
  int span=step==UpdateDownloading?190:measureText(b.label,14,FW_NORMAL);
  b.text={x-span,12,x,52};
  if(step==UpdateDownloading){b.text={x-span,15,x,35};b.bar={x-span,38,x,42};b.pill={x-span-14,12,cw-28,52};return b;}
  x-=span+10;
  b.icon={x-16,12,x,52};
  b.pill={x-16-14,12,cw-28,52};
  return b;
}
double settingsOffset=0,settingsTarget=0;
Clock::time_point settingsTick;
constexpr int settingsTop=116;
int settingsLimit(int heightDip){return std::max(0,settingsRows.bottom-heightDip);}
// Device pixels of each Settings control hidden above the clip line; the control is shortened from the top
// and draws its content shifted up by this much. A window region left the parent unable to repaint that strip.
std::map<int,int> settingsCut;
struct KeptRow{HBITMAP bitmap=nullptr;std::wstring key;};
std::map<int,KeptRow> settingsRowCache;
void dropSettingsRows(){for(auto &entry:settingsRowCache)if(entry.second.bitmap)DeleteObject(entry.second.bitmap);settingsRowCache.clear();}
void clipSettings(){
  for(int id:{121,103,104,105,111,112,113,114,115,119,120}){
    HWND row=GetDlgItem(libraryWindow,id);
    RECT box;GetWindowRect(row,&box);MapWindowPoints(nullptr,libraryWindow,(POINT*)&box,2);
    bool show=settingsPage && box.bottom>px(settingsTop);
    if(!!(GetWindowLongPtr(row,GWL_STYLE)&WS_VISIBLE)!=show)ShowWindow(row,show?SW_SHOWNA:SW_HIDE);
  }
}
// Moves only the Settings rows and the Updates buttons, so a scroll step doesn't lay out the whole window.
void placeSettings(HWND w,int cw,bool measure=true){
  static UpdateCard card;
  int scrolled=(int)std::lround(settingsOffset);
  HDWP batch=BeginDeferWindowPos(12);
  auto place=[&](int id,int x,int y,int span,int tall){
    int cut=std::clamp(settingsTop-y,0,tall);
    settingsCut[id]=px(y+cut)-px(y);
    HWND child=GetDlgItem(w,id);
    RECT now;GetWindowRect(child,&now);MapWindowPoints(nullptr,w,(POINT*)&now,2);
    RECT want{px(x),px(y+cut),px(x)+px(span),px(y+cut)+px(tall-cut)};
    if(EqualRect(&now,&want))return;
    if(batch)batch=DeferWindowPos(batch,child,nullptr,want.left,want.top,want.right-want.left,want.bottom-want.top,
                                  SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOREDRAW);
  };
  for(auto [id,top]:settingsRows.top)place(id,sideWidth+20,top-scrolled,cw-sideWidth-48,settingsRows.tall[id]);
  if(measure)card=updateCard(cw,0);
  HWND action=GetDlgItem(w,119);
  wchar_t now[32]{};GetWindowText(action,now,32);
  if(wcscmp(now,card.label))SetWindowText(action,card.label);
  if(!!IsWindowEnabled(action)!=card.enabled)EnableWindow(action,card.enabled);
  place(119,card.action.left,card.action.top-scrolled,card.action.right-card.action.left,32);
  place(120,card.link.left,card.link.top-scrolled,card.link.right-card.link.left,32);
  if(batch)EndDeferWindowPos(batch);
  clipSettings();
}
// Shows Settings at settingsOffset: only the Settings column changes, so it and its rows repaint together as one frame.
void showSettingsOffset(HWND w){
  RECT client;GetClientRect(w,&client);
  placeSettings(w,dip(client.right),false);
  RECT area{px(sideWidth+8),px(settingsTop),client.right,client.bottom};
  RedrawWindow(w,&area,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
}
// The Settings scroll bar in layout units: a thin thumb that widens under the pointer and can be dragged.
bool settingsBarHot=false,settingsDragging=false;int settingsGrab=0;
RECT settingsThumb(int cw,int ch){
  int limit=settingsLimit(ch);
  if(!limit)return {};
  int view=ch-settingsTop,tall=std::max(28,view*view/(view+limit)),top=settingsTop+(int)((view-tall)*settingsOffset/limit);
  return {cw-14,top,cw-2,top+tall};
}
bool overSettingsBar(POINT p,int cw,int ch){return settingsPage && settingsLimit(ch) && p.x>=cw-14 && p.y>=settingsTop;}
void scrollSettings(double target){
  if(settingsDragging) return;
  RECT client;GetClientRect(libraryWindow,&client);
  settingsTarget=std::clamp(target,0.,(double)settingsLimit(dip(client.bottom)));
  if(settingsMoving) return;
  settingsMoving=true;settingsTick=Clock::now();
  SetTimer(libraryWindow,8,USER_TIMER_MINIMUM,nullptr);
}
void setUiPage(bool settings) {
  bool restore=settings && sideFull;
  if(restore){sideFull=mainOff=autoFull=false;sideWidth=sideLast;}
  settingsPage = settings;
  titleHot = false;
  ShowWindow(GetDlgItem(libraryWindow, 102), !settings && (!mainOff || sideFull) ? SW_SHOW : SW_HIDE);
  ShowWindow(GetDlgItem(libraryWindow, 109), !settings && (!mainOff || sideFull) ? SW_SHOW : SW_HIDE);
  if(settings)settingsOffset=settingsTarget=0;
  for (int id : {121, 103, 104, 105, 107, 111, 112, 113, 114, 115, 119, 120})
    ShowWindow(GetDlgItem(libraryWindow, id), settings ? SW_SHOW : SW_HIDE);
  SendMessage(GetDlgItem(libraryWindow, 103), BM_SETCHECK,
              maximumSavings ? BST_UNCHECKED : BST_CHECKED, 0);
  SendMessage(GetDlgItem(libraryWindow, 104), BM_SETCHECK,
              maximumSavings ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessage(GetDlgItem(libraryWindow, 105), BM_SETCHECK,
              batteryRule ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessage(GetDlgItem(libraryWindow, 111), BM_SETCHECK,
              batteryFps ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessage(GetDlgItem(libraryWindow, 112), BM_SETCHECK, accentMode ? BST_UNCHECKED : BST_CHECKED, 0);
  SendMessage(GetDlgItem(libraryWindow, 113), BM_SETCHECK, accentMode ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessage(GetDlgItem(libraryWindow, 114), BM_SETCHECK, startsWithWindows() ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessage(GetDlgItem(libraryWindow, 115), BM_SETCHECK, updates.enabled ? BST_CHECKED : BST_UNCHECKED, 0);
  for(int id:{121,103,104,105,106,111,112,113,114,115,119,120})InvalidateRect(GetDlgItem(libraryWindow,id),nullptr,FALSE);
  InvalidateRect(libraryWindow, nullptr, FALSE);
  {RECT client;GetClientRect(libraryWindow,&client);SendMessage(libraryWindow,WM_SIZE,SIZE_RESTORED,MAKELPARAM(client.right,client.bottom));}
}
// The Library's own list: rows while narrow, tiles once wide, scrolled by pixels.
HWND libraryScroll=nullptr,tileMenu=nullptr;
double scrollOffset=0,scrollTarget=0;
Clock::time_point scrollTick;
bool scrollMoving=false,scrollHot=false,scrollDragging=false,hotMore=false;
int scrollGrab=0,menuHot=-1;
// How far each tile is lifted by hover, 0 to 1; animated by the list's timer 2.
std::vector<float> lift;
Clock::time_point liftTick;
bool lifting=false;
void startLift(){
  if(!libraryScroll)return;
  if(!lifting){lifting=true;liftTick=Clock::now();}
  SetTimer(libraryScroll,2,USER_TIMER_MINIMUM,nullptr);
}
bool playbackBusy(){
  static const bool forced=GetEnvironmentVariableW(L"LITELY_TEST_BUSY",nullptr,0)!=0;
  return forced || applyingPause || freezePending || (!paused && !batteryOverride && !covered && !source.empty() && !presented && !sourceGone);
}
struct Cells{int cols,wide,tall,strip;};
Cells cellsFor(RECT r,bool grid){
  if(!grid){
    int strip=(int)libraryFiles.size()*px(72)>r.bottom?px(10):0;
    return {1,std::max(1,(int)r.right-strip),px(72),strip};
  }
  int usable=std::max(1,(int)r.right-px(10)),cols=std::max(1,usable/px(176)),wide=usable/cols;
  return {cols,wide,px((dip(wide)-16)*9/16+66),px(10)};
}
Cells cells(){RECT r;GetClientRect(libraryScroll,&r);return cellsFor(r,gridMode());}
int scrollView(){RECT r;GetClientRect(libraryScroll,&r);return r.bottom;}
int scrollContent(){auto c=cells();return ((int)libraryFiles.size()+c.cols-1)/c.cols*c.tall;}
int scrollLimit(){return std::max(0,scrollContent()-scrollView());}
RECT scrollThumb(){
  RECT r;GetClientRect(libraryScroll,&r);
  int limit=scrollLimit();
  if(!limit)return {};
  int tall=std::max(px(28),(int)((double)r.bottom*r.bottom/scrollContent()));
  int top=(int)((r.bottom-tall)*scrollOffset/limit);
  return {r.right-px(7),top+px(2),r.right-px(3),top+tall-px(2)};
}
void placeList(){
  if(!libraryScroll)return;
  int limit=scrollLimit();
  scrollTarget=std::clamp(scrollTarget,0.,(double)limit);
  scrollOffset=std::clamp(scrollOffset,0.,(double)limit);
  InvalidateRect(libraryScroll,nullptr,FALSE);
}
void scrollTo(double target,bool animate){
  scrollTarget=std::clamp(target,0.,(double)scrollLimit());
  if(animate){
    if(scrollMoving)return;
    scrollMoving=true;scrollTick=Clock::now();
    SetTimer(libraryScroll,1,USER_TIMER_MINIMUM,nullptr);
  }
  else{scrollOffset=scrollTarget;placeList();}
}
void scrollReveal(int index,bool animate){
  if(index<0 || !libraryScroll)return;
  auto c=cells();
  double top=index/c.cols*(double)c.tall,target=scrollTarget;
  if(top<target)target=top;
  else if(top+c.tall>target+scrollView())target=top+c.tall-scrollView();
  if(target!=scrollTarget)scrollTo(target,animate);
}
RECT cellRect(int i){
  auto c=cells();int x=i%c.cols*c.wide,y=i/c.cols*c.tall-(int)std::lround(scrollOffset);
  return {x,y,x+c.wide,y+c.tall};
}
int cellAt(POINT p){
  auto c=cells();
  if(p.x<0 || p.x>=c.cols*c.wide || p.y<0)return -1;
  int i=(int)((p.y+std::lround(scrollOffset))/c.tall)*c.cols+p.x/c.wide;
  return i<(int)libraryFiles.size()?i:-1;
}
float liftAmount(int i){
  float t=i>=0 && i<(int)lift.size()?lift[i]:0;
  return t*t*(3-2*t);
}
// A lifted tile grows about 4% around its centre and rises 2 units.
RECT liftedRect(int i){
  RECT cell=cellRect(i);
  float e=liftAmount(i);
  int growX=(int)std::lround((cell.right-cell.left)*.02f*e),growY=(int)std::lround((cell.bottom-cell.top)*.02f*e),rise=(int)std::lround(px(2)*e);
  RECT box{cell.left-growX,cell.top-growY-rise,cell.right+growX,cell.bottom+growY-rise};
  // The list can't draw outside itself, so a tile at its edge grows inward instead of being clipped.
  RECT view;GetClientRect(libraryScroll,&view);view.right-=cells().strip;
  if(cell.top>=0 && box.top<0)OffsetRect(&box,0,-box.top);
  if(cell.left>=0 && box.left<0)OffsetRect(&box,-box.left,0);
  if(cell.right<=view.right && box.right>view.right)OffsetRect(&box,view.right-box.right,0);
  return box;
}
RECT moreRect(int i){
  RECT cell=liftedRect(i);
  return {cell.right-px(42),cell.top+px(14),cell.right-px(14),cell.top+px(42)};
}
void selectRow(int i,bool notify){
  if(i<0 || i>=(int)libraryFiles.size())return;
  selectedRow=i;
  scrollReveal(i,true);
  InvalidateRect(libraryScroll,nullptr,FALSE);
  if(notify)SendMessage(GetParent(libraryScroll),WM_COMMAND,MAKEWPARAM(100,LBN_SELCHANGE),(LPARAM)libraryScroll);
}
std::unique_ptr<Gdiplus::Bitmap> readTile(const fs::path &path){
  Gdiplus::Bitmap file(path.c_str());
  if(file.GetLastStatus()!=Gdiplus::Ok)return {};
  auto tile=std::make_unique<Gdiplus::Bitmap>(480,270,PixelFormat32bppPARGB);
  Gdiplus::Graphics g(tile.get());
  float sw=(float)file.GetWidth(),sh=(float)file.GetHeight(),scale=std::min(sw/480,sh/270);
  g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
  if(g.DrawImage(&file,Gdiplus::RectF(0,0,480,270),(sw-480*scale)/2,(sh-270*scale)/2,480*scale,270*scale,Gdiplus::UnitPixel)!=Gdiplus::Ok)return {};
  return tile;
}
// The item on the desktop shows its status, then its format.
void paintDetail(HDC buffer,int i,RECT r){
  if(_wcsicmp(libraryFiles[i].c_str(),source.c_str())){paintText(buffer,videoDetails[i],r,12,cSmall);return;}
  int used=paintText(buffer,paused||batteryOverride?L"On desktop · paused":sourceGone?L"On desktop · not found":L"On desktop",r,12,cAccent);
  if(!videoDetails[i].empty() && r.left+used<r.right)paintText(buffer,L" · "+videoDetails[i],{r.left+used,r.top,r.right,r.bottom},12,cSmall);
}
void drawCell(HDC buffer,RECT r,int i,bool selected,bool hot,bool more,bool focus,bool grid){
  if(!grid){
  fillRect(buffer,r,cSidebar);
  RECT card{r.left+2,r.top+2,r.right-2,r.bottom-2};
  COLORREF fill=selected?cSelected:hot?cHover:cSidebar;
  if(selected){fillRound(buffer,card,cSelectedLine,4);InflateRect(&card,-1,-1);}
  if(selected || hot)fillRound(buffer,card,fill,4);
  RECT thumb{r.left+12,r.top+14,r.left+68,r.top+58};
  if(i<(int)rowImages.size() && rowImages[i] && rowImages[i]->GetLastStatus()==Gdiplus::Ok)
    drawCover(buffer,rowImages[i].get(),thumb);
  else{fillRound(buffer,thumb,cRaised,4);paintIcon(buffer,L"",thumb,16,cMuted);}
  roundCorners(buffer,thumb,4,fill);
  paintText(buffer,displayName(libraryFiles[i]),{r.left+80,r.top+15,r.right-8,r.top+35},14,cText,FW_SEMIBOLD);
  paintDetail(buffer,i,{r.left+80,r.top+37,r.right-8,r.bottom-8});
  if(focus)focusRing(buffer,{r.left+2,r.top+2,r.right-2,r.bottom-2},4);
    return;
  }
  fillRect(buffer,r,cSidebar);
  RECT card{r.left+2,r.top+2,r.right-2,r.bottom-2};
  COLORREF fill=selected?cSelected:hot?cHover:cSidebar;
  if(selected){fillRound(buffer,card,cSelectedLine,8);InflateRect(&card,-1,-1);}
  if(selected || hot)fillRound(buffer,card,fill,7);
  RECT thumb{r.left+8,r.top+8,r.right-8,r.top+8+(r.right-r.left-16)*9/16};
  // Hover repaints the same tile every tick. PreviewReady invalidates the row when artwork arrives.
  if(!tileImages[i] && !rowCache[i].triedTile){
    rowCache[i].triedTile=true;
    try{tileImages[i]=readTile(artworkPath(libraryFiles[i]));}
    catch(const fs::filesystem_error&){ /* A disconnected source keeps its placeholder. */ }
  }
  if(tileImages[i] && tileImages[i]->GetLastStatus()==Gdiplus::Ok)drawCover(buffer,tileImages[i].get(),thumb);
  else{fillRound(buffer,thumb,cRaised,4);paintIcon(buffer,L"",thumb,22,cMuted);}
  roundCorners(buffer,thumb,4,fill);
  if(hot){
    RECT dots{thumb.right-34,thumb.top+6,thumb.right-6,thumb.top+34};
    fillRound(buffer,dots,more?cSelected:cWindow,4,more?255:215);
    paintIcon(buffer,L"",dots,14,cText);
  }
  paintText(buffer,displayName(libraryFiles[i]),{r.left+8,thumb.bottom+8,r.right-8,thumb.bottom+28},14,cText,FW_SEMIBOLD);
  paintDetail(buffer,i,{r.left+8,thumb.bottom+30,r.right-8,thumb.bottom+48});
  if(focus)focusRing(buffer,{r.left+2,r.top+2,r.right-2,r.bottom-2},8);
}
const wchar_t *actionCaption();
RECT menuItem(int k){int top=5+k*34+(k==2?9:0);return {5,top,171,top+34};}
void closeTileMenu(){
  if(!tileMenu)return;
  HWND menuWindow=tileMenu;tileMenu=nullptr;menuHot=-1;
  ReleaseCapture();DestroyWindow(menuWindow);
  if(libraryScroll)InvalidateRect(libraryScroll,nullptr,FALSE);
}
LRESULT CALLBACK tileMenuProc(HWND w,UINT m,WPARAM a,LPARAM b){
  auto itemAt=[&](LPARAM where){
    POINT p{dip(GET_X_LPARAM(where)),dip(GET_Y_LPARAM(where))};
    for(int k=0;k<3;k++){RECT item=menuItem(k);if(PtInRect(&item,p))return k;}
    return -1;
  };
  switch(m){
  case WM_ERASEBKGND:return 1;
  case WM_PAINT:{
    PAINTSTRUCT ps;HDC dc=BeginPaint(w,&ps);
    RECT r;GetClientRect(w,&r);
    HDC buffer=CreateCompatibleDC(dc);HBITMAP bitmap=CreateCompatibleBitmap(dc,r.right,r.bottom);
    auto old=SelectObject(buffer,bitmap);
    panel(buffer,r,cLine);
    RECT inner{1,1,r.right-1,r.bottom-1};panel(buffer,inner,cRaised);
    for(int k=0;k<3;k++){
      RECT item=menuItem(k);
      if(k==menuHot)fillRound(buffer,item,cHover,4);
      paintText(buffer,k==0?actionCaption():k==1?L"Rename":L"Remove",{item.left+12,item.top,item.right-8,item.bottom},14,
                k==2?RGB(255,154,168):cText,FW_NORMAL,DT_VCENTER|DT_SINGLELINE,nullptr,true);
    }
    {UiDC mapping(buffer);panel(buffer,{11,77,165,78},cLine);}
    BitBlt(dc,0,0,r.right,r.bottom,buffer,0,0,SRCCOPY);
    SelectObject(buffer,old);DeleteObject(bitmap);DeleteDC(buffer);
    EndPaint(w,&ps);return 0;
  }
  case WM_MOUSEMOVE:{int k=itemAt(b);if(k!=menuHot){menuHot=k;InvalidateRect(w,nullptr,FALSE);}return 0;}
  case WM_LBUTTONDOWN:case WM_RBUTTONDOWN:{
    RECT r;GetClientRect(w,&r);POINT p{GET_X_LPARAM(b),GET_Y_LPARAM(b)};
    if(!PtInRect(&r,p))closeTileMenu();
    return 0;
  }
  case WM_LBUTTONUP:{
    int k=itemAt(b);
    if(k<0)return 0;
    closeTileMenu();
    PostMessage(libraryWindow,WM_COMMAND,k==0?102:k==1?110:109,0);
    return 0;
  }
  case WM_CAPTURECHANGED:if(tileMenu==w){tileMenu=nullptr;menuHot=-1;DestroyWindow(w);}return 0;
  }
  return DefWindowProc(w,m,a,b);
}
void openTileMenu(int i){
  closeTileMenu();
  selectRow(i,true);
  RECT more=moreRect(i);POINT at{more.right,more.bottom+px(6)};
  ClientToScreen(libraryScroll,&at);
  tileMenu=CreateWindowEx(WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE,L"LitelyMenu",L"",WS_POPUP,at.x-px(176),at.y,px(176),px(121),
                          libraryWindow,nullptr,instance,nullptr);
  if(!tileMenu)return;
  int round=2;DwmSetWindowAttribute(tileMenu,33,&round,sizeof round);
  ShowWindow(tileMenu,SW_SHOWNOACTIVATE);
  SetCapture(tileMenu);
}
unsigned cellKey(int i,bool grid,bool focus){
  bool chosen=i==selectedRow,hot=i==hoveredRow;
  return 128|(chosen?1:0)|(hot?2:0)|(chosen && focus?4:0)|(!_wcsicmp(libraryFiles[i].c_str(),source.c_str())?8:0)|
         (paused||batteryOverride?16:0)|(grid?32:0)|(hot && hotMore?64:0)|(sourceGone?256:0);
}
void renderCell(HDC reference,HDC cell,int i,const Cells &c,unsigned key,bool grid,bool focus){
  if((int)rowCache.size()<=i)rowCache.resize(libraryFiles.size());
  if((int)tileImages.size()<=i)tileImages.resize(libraryFiles.size());
  auto &kept=rowCache[i];
  if(kept.bitmap)DeleteObject(kept.bitmap);
  kept={CreateCompatibleBitmap(reference,c.wide,c.tall),key,c.wide,c.tall};
  bool chosen=i==selectedRow,hot=i==hoveredRow;
  auto before=SelectObject(cell,kept.bitmap);
  drawCell(cell,{0,0,dip(c.wide),dip(c.tall)},i,chosen,hot,hot && hotMore,chosen && focus,grid);
  SelectObject(cell,before);
}
// Renders the tiles that will be visible at the panel's final width before the motion starts.
void warmCells(int panelWidth){
  bool grid=panelWidth>=400;
  if(!grid || !libraryScroll)return;
  RECT r;GetClientRect(libraryScroll,&r);r.right=px(panelWidth-24);
  auto c=cellsFor(r,grid);
  int count=(int)libraryFiles.size(),first=(int)scrollOffset/c.tall*c.cols,last=std::min(count,first+((int)r.bottom/c.tall+2)*c.cols);
  HDC dc=GetDC(libraryScroll),cell=CreateCompatibleDC(dc);
  bool focus=GetFocus()==libraryScroll && keyboardCues(libraryScroll);
  for(int i=first;i<last;i++){
    unsigned key=cellKey(i,grid,focus);
    if((int)rowCache.size()>i && rowCache[i].bitmap && rowCache[i].key==key && rowCache[i].wide==c.wide && rowCache[i].tall==c.tall)continue;
    renderCell(dc,cell,i,c,key,grid,focus);
  }
  DeleteDC(cell);ReleaseDC(libraryScroll,dc);
}
// Test hook: with LITELY_TEST_LOG set, each live resize appends how long its layouts and paints took.
bool liveResize=false,resizedLive=false;
std::vector<double> resizeLayouts,resizePaints,resizeListPaints;
struct ResizeTimer{
  std::vector<double> *into;Clock::time_point began=Clock::now();
  ~ResizeTimer(){if(into && liveResize)into->push_back(std::chrono::duration<double,std::milli>(Clock::now()-began).count());}
};
void logResize(){
  wchar_t log[MAX_PATH];
  if(GetEnvironmentVariableW(L"LITELY_TEST_LOG",log,MAX_PATH)){
    std::wofstream out(log,std::ios::app);
    out<<std::fixed<<std::setprecision(1)<<L"resize";
    for(auto *list:{&resizeLayouts,&resizePaints,&resizeListPaints}){
      auto v=*list;std::sort(v.begin(),v.end());
      out<<L" | "<<(list==&resizeLayouts?L"layouts ":list==&resizePaints?L"paints ":L"list paints ")<<v.size();
      if(!v.empty())out<<L" median "<<v[v.size()/2]<<L" ms p95 "<<v[v.size()*95/100]<<L" ms";
    }
    out<<std::endl;
  }
  resizeLayouts.clear();resizePaints.clear();resizeListPaints.clear();
}
LRESULT CALLBACK scrollProc(HWND w,UINT m,WPARAM a,LPARAM b){
  switch(m){
  case WM_GETDLGCODE:return DLGC_WANTARROWS;
  case WM_SETFOCUS:case WM_KILLFOCUS:InvalidateRect(w,nullptr,FALSE);return 0;
  case WM_SIZE:placeList();return 0;
  case WM_ERASEBKGND:return 1;
  case WM_PAINT:{
    ResizeTimer timing{&resizeListPaints};
    // Each cell is drawn once into its own image; a frame is those images copied into one off-screen page.
    PAINTSTRUCT ps;HDC dc=BeginPaint(w,&ps);
    RECT r;GetClientRect(w,&r);
    HDC buffer=CreateCompatibleDC(dc),cell=CreateCompatibleDC(dc);
    bool owned;HBITMAP bitmap=canvasFor(0,dc,r.right,r.bottom,owned);
    auto old=SelectObject(buffer,bitmap);
    panel(buffer,r,cSidebar);
    auto c=cells();bool grid=gridMode(),focus=GetFocus()==w && keyboardCues(w);
    int count=(int)libraryFiles.size(),offset=(int)std::lround(scrollOffset);
    if((int)rowCache.size()<count)rowCache.resize(count);
    if((int)tileImages.size()<count)tileImages.resize(count);
    if((int)lift.size()<count)lift.resize(count);
    // Keep a page either side for reverse scrolling. Resizes pre-render the destination layout.
    int margin=std::max<int>(r.bottom,c.tall);
    std::vector<int> raised;
    for(int i=0;i<count;i++){
      int x=i%c.cols*c.wide,y=i/c.cols*c.tall-offset;
      if(y+c.tall<=0 || y>=r.bottom){
        if(!fastDraw && (y+c.tall<=-margin || y>=r.bottom+margin) && (rowCache[i].bitmap || tileImages[i]))
          dropRow(i);
        continue;
      }
      if(grid && !fastDraw && lift[i]>.001f){
        if(i==hoveredRow)raised.push_back(i);else raised.insert(raised.begin(),i);
        continue;
      }
      unsigned key=cellKey(i,grid,focus);
      auto &kept=rowCache[i];
      if(!kept.bitmap || kept.key!=key || kept.wide!=c.wide || kept.tall!=c.tall){
        if(fastDraw && grid && kept.bitmap && kept.key==key){
          // Mid-animation: scale the finished tile instead of redrawing it; the last frame redraws it sharp.
          auto before=SelectObject(cell,kept.bitmap);
          BLENDFUNCTION opaque{AC_SRC_OVER,0,255,0};
          GdiAlphaBlend(buffer,x,y,c.wide,c.tall,cell,0,0,kept.wide,kept.tall,opaque);
          SelectObject(cell,before);
          continue;
        }
        renderCell(dc,cell,i,c,key,grid,focus);
      }
      auto before=SelectObject(cell,kept.bitmap);
      BitBlt(buffer,x,y,c.wide,c.tall,cell,0,0,SRCCOPY);
      SelectObject(cell,before);
    }
    for(int i:raised){
      // Drawn last and at its lifted size, over a soft shadow; only the card is copied, so neighbours stay visible.
      RECT box=liftedRect(i);
      int wide=box.right-box.left,tall=box.bottom-box.top;
      float e=liftAmount(i);
      for(int k=4;k>=1;k--){
        RECT shade{dip(box.left)+4-k*2,dip(box.top)+4+k,dip(box.right)-4+k*2,dip(box.bottom)+2+k*2};
        fillRound(buffer,shade,RGB(0,0,0),12,(BYTE)(16*e));
      }
      HBITMAP image=CreateCompatibleBitmap(dc,wide,tall);
      auto before=SelectObject(cell,image);
      drawCell(cell,{0,0,dip(wide),dip(tall)},i,i==selectedRow,i==hoveredRow,i==hoveredRow && hotMore,i==selectedRow && focus,true);
      TransparentBlt(buffer,box.left,box.top,wide,tall,cell,0,0,wide,tall,cSidebar);
      SelectObject(cell,before);DeleteObject(image);
    }
    RECT thumb=scrollThumb();
    if(thumb.bottom>thumb.top)
      fillRound(buffer,{dip(thumb.left),dip(thumb.top),dip(thumb.right),dip(thumb.bottom)},scrollHot||scrollDragging?cMuted:cLine,2);
    BitBlt(dc,ps.rcPaint.left,ps.rcPaint.top,ps.rcPaint.right-ps.rcPaint.left,ps.rcPaint.bottom-ps.rcPaint.top,buffer,ps.rcPaint.left,ps.rcPaint.top,SRCCOPY);
    SelectObject(buffer,old);if(owned)DeleteObject(bitmap);DeleteDC(buffer);DeleteDC(cell);
    EndPaint(w,&ps);return 0;
  }
  case WM_MOUSEWHEEL:
    closeTileMenu();
    scrollTo(scrollTarget-GET_WHEEL_DELTA_WPARAM(a)/120.*px(96),true);return 0;
  case WM_TIMER:{
    if(a==2){
      auto now=Clock::now();
      float step=(float)(std::chrono::duration<double,std::milli>(now-liftTick).count()/200);
      liftTick=now;
      bool moving=false;
      if(lift.size()<libraryFiles.size())lift.resize(libraryFiles.size());
      for(int i=0;i<(int)lift.size();i++){
        float target=i==hoveredRow && gridMode() && !fastDraw?1.f:0.f;
        if(lift[i]!=target){lift[i]=target>lift[i]?std::min(target,lift[i]+step):std::max(target,lift[i]-step);moving=true;}
      }
      if(!moving){KillTimer(w,2);lifting=false;}
      InvalidateRect(w,nullptr,FALSE);UpdateWindow(w);
      return 0;
    }
    // Eased by elapsed time, so uneven timer ticks still move evenly.
    auto now=Clock::now();
    double gap=scrollTarget-scrollOffset,step=1-std::exp(-std::chrono::duration<double,std::milli>(now-scrollTick).count()/55);
    scrollTick=now;
    if(std::abs(gap)<.75){scrollOffset=scrollTarget;KillTimer(w,1);scrollMoving=false;}
    else scrollOffset+=gap*step;
    InvalidateRect(w,nullptr,FALSE);UpdateWindow(w);return 0;
  }
  case WM_LBUTTONDOWN:{
    SendMessage(w,WM_CHANGEUISTATE,MAKEWPARAM(UIS_SET,UISF_HIDEFOCUS),0);
    SetFocus(w);
    POINT p{GET_X_LPARAM(b),GET_Y_LPARAM(b)};RECT r;GetClientRect(w,&r);
    RECT thumb=scrollThumb();
    if(thumb.bottom>thumb.top && p.x>=r.right-px(10)){
      if(p.y<thumb.top)scrollTo(scrollTarget-scrollView(),true);
      else if(p.y>=thumb.bottom)scrollTo(scrollTarget+scrollView(),true);
      else{scrollDragging=true;scrollGrab=p.y-thumb.top;SetCapture(w);}
      return 0;
    }
    int hit=cellAt(p);
    if(hit<0)return 0;
    if(gridMode()){
      RECT more=moreRect(hit);
      if(PtInRect(&more,p)){openTileMenu(hit);return 0;}
    }
    // A grid tile goes on the desktop as part of this click, so its button reads as the wallpaper's from the start.
    bool grid=gridMode();
    if(grid)clickedSource=libraryFiles[hit];
    selectRow(hit,true);
    if(grid){SendMessage(GetParent(w),WM_COMMAND,MAKEWPARAM(100,9),(LPARAM)w);clickedSource.clear();}
    return 0;
  }
  case WM_LBUTTONDBLCLK:{
    POINT p{GET_X_LPARAM(b),GET_Y_LPARAM(b)};
    if(!gridMode() && cellAt(p)>=0)SendMessage(GetParent(w),WM_COMMAND,MAKEWPARAM(100,LBN_DBLCLK),(LPARAM)w);
    return 0;
  }
  case WM_KEYDOWN:{
    int cols=cells().cols,count=(int)libraryFiles.size(),next=selectedRow;
    if(a==VK_UP)next-=cols;else if(a==VK_DOWN)next+=cols;
    else if(a==VK_LEFT && cols>1)next--;else if(a==VK_RIGHT && cols>1)next++;
    else if(a==VK_HOME)next=0;else if(a==VK_END)next=count-1;
    else if(a==VK_F2){SendMessage(GetParent(w),WM_COMMAND,110,0);return 0;}
    else break;
    SendMessage(w,WM_CHANGEUISTATE,MAKEWPARAM(UIS_CLEAR,UISF_HIDEFOCUS),0);
    if(next>=0 && next<count && next!=selectedRow)selectRow(next,true);
    return 0;
  }
  case WM_MOUSEMOVE:{
    POINT p{GET_X_LPARAM(b),GET_Y_LPARAM(b)};RECT r;GetClientRect(w,&r);
    if(scrollDragging){
      RECT thumb=scrollThumb();int span=scrollView()-(thumb.bottom-thumb.top+px(4));
      KillTimer(w,1);scrollMoving=false;
      if(span>0)scrollTo((p.y-scrollGrab)*(double)scrollLimit()/span,false);
      return 0;
    }
    int hit=cellAt(p);bool more=false,bar=scrollLimit() && p.x>=r.right-px(10);
    if(hit>=0 && gridMode()){RECT dots=moreRect(hit);more=PtInRect(&dots,p)!=0;}
    if(hit!=hoveredRow){hoveredRow=hit;startLift();}
    if(more!=hotMore || bar!=scrollHot){hotMore=more;scrollHot=bar;InvalidateRect(w,nullptr,FALSE);}
    TRACKMOUSEEVENT leave{sizeof leave,TME_LEAVE,w,0};TrackMouseEvent(&leave);
    return 0;
  }
  case WM_LBUTTONUP:if(scrollDragging){scrollDragging=false;ReleaseCapture();InvalidateRect(w,nullptr,FALSE);}return 0;
  case WM_MOUSELEAVE:
    // Test hook: LITELY_TEST_HOVER keeps a simulated hover, which the real cursor would otherwise cancel.
    static const bool holdHover=GetEnvironmentVariableW(L"LITELY_TEST_HOVER",nullptr,0)!=0;
    if(!tileMenu && !holdHover){hoveredRow=-1;hotMore=false;startLift();}
    scrollHot=false;InvalidateRect(w,nullptr,FALSE);return 0;
  }
  return DefWindowProc(w,m,a,b);
}
// The divider between the Library and the preview: drag to resize, click to expand or restore.
std::vector<Clock::time_point> sideFrames;
// Test hook: with LITELY_TEST_LOG set, each expand or collapse appends its frame timing.
void logSideFrames(){
  wchar_t log[MAX_PATH];
  if(sideFrames.size()>1 && GetEnvironmentVariableW(L"LITELY_TEST_LOG",log,MAX_PATH)){
    std::vector<double> gaps;
    for(size_t i=1;i<sideFrames.size();i++)gaps.push_back(std::chrono::duration<double,std::milli>(sideFrames[i]-sideFrames[i-1]).count());
    std::sort(gaps.begin(),gaps.end());
    double total=std::chrono::duration<double,std::milli>(sideFrames.back()-sideFrames.front()).count();
    std::wofstream out(log,std::ios::app);
    out<<std::fixed<<std::setprecision(1)<<L"side frames "<<sideFrames.size()<<L" over "<<total<<L" ms, median "<<gaps[gaps.size()/2]
       <<L" ms, worst "<<gaps.back()<<L" ms"<<std::endl;
  }
  sideFrames.clear();
}
bool splitHot=false,splitDrag=false,splitMoved=false,sideAnimating=false,sideTargetFull=false;
int splitStartX=0,splitStartWidth=0;
double sideFrom=0,sideTo=0;
Clock::time_point sideStart,barStart;
bool overSplit(POINT p){return p.y>65 && p.x>=sideWidth-9 && p.x<=sideWidth+10;}
void applySide(int wanted,bool full){
  RECT client;GetClientRect(libraryWindow,&client);int cw=dip(client.right);
  sideFull=full;
  sideWidth=full?cw-14:std::clamp(wanted,236,std::max(236,sideAnimating || splitDrag?cw-14:cw-500));
  mainOff=sideFull || cw-sideWidth<(sideAnimating || splitDrag?330:486);
  ShowWindow(GetDlgItem(libraryWindow,102),!settingsPage && (!mainOff || sideFull)?SW_SHOW:SW_HIDE);
  ShowWindow(GetDlgItem(libraryWindow,109),!settingsPage && (!mainOff || sideFull)?SW_SHOW:SW_HIDE);
  SendMessage(libraryWindow,WM_SIZE,SIZE_RESTORED,MAKELPARAM(client.right,client.bottom));
  // Paint the window and every control in one pass, so moved controls never show a stale frame.
  RedrawWindow(libraryWindow,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
}
void saveSide(){
  auto file=(folder/L"settings.ini").wstring();
  WritePrivateProfileStringW(L"wallpaper",L"libraryWidth",std::to_wstring(sideLast).c_str(),file.c_str());
  WritePrivateProfileStringW(L"wallpaper",L"libraryFull",sideFull && !autoFull?L"1":L"0",file.c_str());
}
// While the panel moves, the preview may shrink from its 500-unit minimum to 330, fading out over that band.
float previewRoom(int panelWidth){
  RECT client;GetClientRect(libraryWindow,&client);
  return (float)std::clamp((dip(client.right)-panelWidth-330)/170.,0.,1.);
}
void animateSide(int to,bool full){
  sideTargetFull=full;
  sideFrom=sideWidth;sideTo=to;
  warmCells(to);
  fastDraw=true;
  timeBeginPeriod(1);
  sideStart=Clock::now();sideAnimating=true;
  SetTimer(libraryWindow,5,1,nullptr);
}
// One frame of the panel animation, placed by elapsed time.
bool sideStepping=false;
void stepSide(HWND w){
  sideStepping=true;
  sideFrames.push_back(Clock::now());
  double t = std::min(1., std::chrono::duration<double, std::milli>(Clock::now() - sideStart).count() / 300);
  // Ease in and out, so the panel starts and settles gently instead of jumping on the first frame.
  double eased = t < .5 ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3) / 2;
  if (t >= 1) {
    KillTimer(w, 5);
    timeEndPeriod(1);
    sideAnimating = false;
    fastDraw = liveResize;
    if (!liveResize)
      releaseCanvases();
    previewOpacity = 1;
    if (sideTargetFull) {
      barFade = 0;
      barStart = Clock::now();
      SetTimer(w, 7, 1, nullptr);
    }
    applySide((int)sideTo, sideTargetFull);
    saveSide();
    logSideFrames();
  } else {
    // Growing to full follows the window edge, which may still be moving while the user resizes.
    RECT now;GetClientRect(w, &now);
    double target = sideTargetFull ? dip(now.right) - 14 : sideTo;
    int next = (int)std::lround(sideFrom + (target - sideFrom) * eased);
    previewOpacity = previewRoom(next);
    applySide(next, false);
  }
  sideStepping=false;
}
void toggleSide(){
  if(settingsPage)setUiPage(false);
  RECT client;GetClientRect(libraryWindow,&client);
  // Collapsing where the preview can't fit would only bounce back.
  if(sideFull && dip(client.right)-236<486)return;
  if(!sideFull)sideLast=sideWidth;
  autoFull=false;
  animateSide(sideFull?sideLast:dip(client.right)-14,!sideFull);
}
// Keep the native button's input, radio grouping and accessibility behavior.
std::wstring coverTitle(int percent){
  return percent>=100?L"Pause only when the desktop is fully covered":L"Pause when "+std::to_wstring(percent)+L"% of the desktop is covered";
}
// Thumb centres sit 22 dip in from each edge, so at either end the thumb lines up with the title.
int coverX(int percent,int span){return 22+MulDiv(percent-10,span-44,90);}
int coverAt(int xDip,int span){
  return std::clamp(10+10*int(std::lround((xDip-22)*9.0/std::max(1,span-44))),10,100);
}
void drawCoverSlider(HDC dc,RECT r,int percent,bool hot,bool pressed,bool focus){
  fillRect(dc,r,cWindow);
  if(hot)fillRound(dc,r,cHover,4);
  int span=r.right-r.left,y=r.top+50,x=r.left+coverX(percent,span);
  paintText(dc,coverTitle(percent),{r.left+12,r.top+12,r.right-12,r.top+32},14,cText,FW_SEMIBOLD,
            DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS,nullptr,true);
  fillRound(dc,{r.left+22,y-2,r.right-22,y+2},cEdge,2);
  fillRound(dc,{r.left+22,y-2,x,y+2},cAccent,2);
  for(int step=10;step<=100;step+=10){int t=r.left+coverX(step,span);fillRound(dc,{t-1,y+8,t+1,y+12},cMuted,1);}
  fillRound(dc,{x-10,y-10,x+10,y+10},pressed?cAccentDown:hot?cAccentHot:cAccent,10);
  RECT dot{x-10,y-10,x+10,y+10};InflateRect(&dot,pressed?-6:hot?-4:-5,pressed?-6:hot?-4:-5);
  fillRound(dc,dot,cInk,6);
  paintText(dc,L"10%",{r.left+12,y+14,r.left+160,y+34},14,cMuted,FW_NORMAL,DT_LEFT|DT_VCENTER|DT_SINGLELINE);
  paintText(dc,L"Fully covered",{r.right-200,y+14,r.right-12,y+34},14,cMuted,FW_NORMAL,DT_RIGHT|DT_VCENTER|DT_SINGLELINE);
  if(focus)focusRing(dc,r,4);
}
void commitCover(HWND w,int percent){
  setCoverPercent(percent);
  SetWindowText(w,coverTitle(coverPercent).c_str());
  InvalidateRect(w,nullptr,FALSE);
}
LRESULT CALLBACK uiButtonProc(HWND w,UINT m,WPARAM a,LPARAM b,UINT_PTR,DWORD_PTR){
  int id=GetDlgCtrlID(w);
  // These controls paint every pixel themselves, so an erase would only flash the old background.
  if(m==WM_ERASEBKGND)return 1;
  if(id==121){
    RECT box;GetClientRect(w,&box);
    int span=dip(box.right),x=dip(GET_X_LPARAM(b)),y=dip(GET_Y_LPARAM(b)+settingsCut[121]);
    // Mouse and Space never reach the button itself, so the slider never sends a click.
    switch(m){
    case WM_GETDLGCODE:return DLGC_WANTARROWS;
    case WM_KEYDOWN:{
      int step=a==VK_LEFT || a==VK_DOWN?-10:a==VK_RIGHT || a==VK_UP?10:0;
      int want=a==VK_HOME?10:a==VK_END?100:step?coverPercent+step:0;
      if(want)commitCover(w,want);
      if(want || a==VK_SPACE)return 0;
      break;
    }
    case WM_KEYUP:if(a==VK_SPACE)return 0;break;
    case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:
      SetFocus(w);
      SendMessage(GetParent(w),WM_CHANGEUISTATE,MAKEWPARAM(UIS_SET,UISF_HIDEFOCUS),0);
      if(y>=36 && y<=66){coverDrag=coverAt(x,span);SetCapture(w);InvalidateRect(w,nullptr,FALSE);}
      return 0;
    case WM_MOUSEMOVE:
      if(coverDrag && GetCapture()==w && coverAt(x,span)!=coverDrag){coverDrag=coverAt(x,span);InvalidateRect(w,nullptr,FALSE);}
      break;
    case WM_LBUTTONUP:case WM_CAPTURECHANGED:
      if(coverDrag){int value=coverDrag;coverDrag=0;if(m==WM_LBUTTONUP)ReleaseCapture();commitCover(w,value);}
      if(m==WM_LBUTTONUP)return 0;
      break;
    }
  }
  if(id==113 && m==WM_LBUTTONUP){
    int k=swatchAt({dip(GET_X_LPARAM(b)),dip(GET_Y_LPARAM(b)+settingsCut[113])});
    if(k>=0 && k<8)accentPick=accentPresets[k];
    else if(k==8)accentPick=accentCustom;
    else if(k>8){accentBefore={accentMode,accentPick};accentPick=cAccent;colorAction=k==9?1:2;}
  }
  if(id==113 && (m==WM_MOUSEMOVE || m==WM_LBUTTONDOWN || m==WM_LBUTTONUP || m==WM_MOUSELEAVE)){
    int hot=m==WM_MOUSELEAVE?-1:swatchAt({dip(GET_X_LPARAM(b)),dip(GET_Y_LPARAM(b)+settingsCut[113])});
    int down=m==WM_LBUTTONDOWN?hot:m==WM_LBUTTONUP || m==WM_MOUSELEAVE?-1:swatchDown;
    if(hot!=swatchHot || down!=swatchDown){swatchHot=hot;swatchDown=down;InvalidateRect(w,nullptr,FALSE);}
  }
  if(m==WM_LBUTTONDOWN)SendMessage(GetParent(w),WM_CHANGEUISTATE,MAKEWPARAM(UIS_SET,UISF_HIDEFOCUS),0);
  if(m==WM_MOUSEMOVE){
    TRACKMOUSEEVENT query{sizeof query,TME_QUERY,w,0};
    TrackMouseEvent(&query);
    if(query.hwndTrack!=w || !(query.dwFlags&TME_LEAVE)){
      TRACKMOUSEEVENT leave{sizeof leave,TME_LEAVE,w,0};
      TrackMouseEvent(&leave);
      if(id!=100)InvalidateRect(w,nullptr,FALSE);
    }
  }else if(m==WM_MOUSELEAVE && id!=100)InvalidateRect(w,nullptr,FALSE);
  return DefSubclassProc(w,m,a,b);
}
void refreshSettings(){
  if(libraryWindow)InvalidateRect(GetDlgItem(libraryWindow,111),nullptr,FALSE);
}
COLORREF hlsColor(double hue,double light,double saturation){
  auto channel=[&](double t){
    double q=light<.5?light*(1+saturation):light+saturation-light*saturation,p=2*light-q;
    t=t-std::floor(t);
    double v=t<1/6.?p+(q-p)*6*t:t<.5?q:t<2/3.?p+(q-p)*(2/3.-t)*6:p;
    return (BYTE)std::lround(v*255);
  };
  return RGB(channel(hue+1/3.),channel(hue),channel(hue-1/3.));
}
// The strongest vivid hue in the image, as a light tone so dark button text stays readable.
COLORREF wallpaperAccent(const fs::path &image){
  Gdiplus::Bitmap file(image.c_str());
  if(file.GetLastStatus()!=Gdiplus::Ok)return CLR_INVALID;
  Gdiplus::Bitmap tiny(64,36,PixelFormat32bppARGB);
  {Gdiplus::Graphics g(&tiny);g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);g.DrawImage(&file,0,0,64,36);}
  Gdiplus::BitmapData data{};Gdiplus::Rect all(0,0,64,36);
  if(tiny.LockBits(&all,Gdiplus::ImageLockModeRead,PixelFormat32bppARGB,&data)!=Gdiplus::Ok)return CLR_INVALID;
  double bins[36]{},xs[36]{},ys[36]{};
  for(int y=0;y<36;y++){
    auto row=reinterpret_cast<const UINT*>(static_cast<const BYTE*>(data.Scan0)+y*data.Stride);
    for(int x=0;x<64;x++){
      double r=(row[x]>>16&255)/255.,g=(row[x]>>8&255)/255.,b=(row[x]&255)/255.;
      double high=std::max({r,g,b}),low=std::min({r,g,b}),chroma=high-low,sat=high>0?chroma/high:0;
      if(high<.18 || sat<.22)continue;
      double hue=high==r?std::fmod((g-b)/chroma+6,6.):high==g?(b-r)/chroma+2:(r-g)/chroma+4;
      hue/=6;
      double weight=sat*sat*std::min(1.,high*1.4);
      int k=(int)(hue*36)%36;
      bins[k]+=weight;xs[k]+=weight*std::cos(hue*6.283185);ys[k]+=weight*std::sin(hue*6.283185);
    }
  }
  tiny.UnlockBits(&data);
  int best=0;double bestScore=-1,peak=0;
  for(int k=0;k<36;k++){
    peak=std::max(peak,bins[k]);
    double score=bins[k]+.6*(bins[(k+35)%36]+bins[(k+1)%36]);
    if(score>bestScore){bestScore=score;best=k;}
  }
  if(peak<3)return CLR_INVALID;
  double x=xs[best]+.6*(xs[(best+35)%36]+xs[(best+1)%36]),y=ys[best]+.6*(ys[(best+35)%36]+ys[(best+1)%36]);
  return hlsColor(std::fmod(std::atan2(y,x)/6.283185+1,1.),.83,.85);
}
COLORREF autoAccent(){
  static fs::path from;static bool hadArt=false;static COLORREF value=defaultAccent;
  if(source.empty())return defaultAccent;
  std::error_code ignored;
  auto art=artworkPath(source);
  bool has=fs::exists(art,ignored);
  if(source!=from || has!=hadArt){
    from=source;hadArt=has;
    COLORREF found=has?wallpaperAccent(art):CLR_INVALID;
    value=found==CLR_INVALID?defaultAccent:found;
  }
  return value;
}
void clearRowCache();
void refreshAccent(){
  COLORREF want=accentMode?accentPick:autoAccent();
  if(want==cAccent)return;
  setAccent(want);
  if(!libraryWindow)return;
  for(auto &row:rowCache)row.key=0;
  RedrawWindow(libraryWindow,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
void saveAccent(){
  wchar_t text[16];
  if(accentMode)swprintf_s(text,L"%02x%02x%02x",GetRValue(accentPick),GetGValue(accentPick),GetBValue(accentPick));
  else wcscpy_s(text,L"auto");
  WritePrivateProfileStringW(L"wallpaper",L"accent",text,(folder/L"settings.ini").c_str());
}
void loadAccent(){
  wchar_t text[16]{};
  GetPrivateProfileStringW(L"wallpaper",L"accent",L"auto",text,16,(folder/L"settings.ini").c_str());
  unsigned value=0;
  accentMode=wcscmp(text,L"auto") && swscanf_s(text,L"%x",&value)==1;
  if(accentMode)accentPick=RGB(value>>16&255,value>>8&255,value&255);
  GetPrivateProfileStringW(L"wallpaper",L"accentCustom",L"",text,16,(folder/L"settings.ini").c_str());
  accentCustom=swscanf_s(text,L"%x",&value)==1?RGB(value>>16&255,value>>8&255,value&255):CLR_INVALID;
}
void saveCustomAccent(){
  wchar_t text[16];
  swprintf_s(text,L"%02x%02x%02x",GetRValue(accentCustom),GetGValue(accentCustom),GetBValue(accentCustom));
  WritePrivateProfileStringW(L"wallpaper",L"accentCustom",text,(folder/L"settings.ini").c_str());
}
// After the presets: the custom color (only once one is made), the color picker and the eyedropper.
RECT swatchRect(int k){
  int x=k<8?44+k*32:316+32*(k-8-(k>8 && accentCustom==CLR_INVALID));
  return {x,40,x+24,64};
}
bool customChosen(){
  return accentMode && accentCustom!=CLR_INVALID && accentPick==accentCustom &&
         std::find(std::begin(accentPresets),std::end(accentPresets),accentPick)==std::end(accentPresets);
}
// Eight presets, then a short divider, the custom color, the color picker and the eyedropper.
void drawSwatches(HDC dc,RECT r){
  for(int k=0;k<11;k++){
    if(k==8 && accentCustom==CLR_INVALID)continue;
    RECT box=swatchRect(k);OffsetRect(&box,r.left,r.top);
    COLORREF fill=k<8?accentPresets[k]:accentCustom;
    bool hot=swatchHot==k,down=hot && swatchDown==k;
    bool chosen=k<8?accentMode && accentPick==accentPresets[k]:k==8 && customChosen();
    if(chosen || hot){RECT ring=box;InflateRect(&ring,3,3);strokeRound(dc,ring,k<=8?fill:cSoft,7,2,chosen?255:110);}
    if(down)InflateRect(&box,-1,-1);
    if(k<=8){fillRound(dc,box,hot && !down?mixColor(fill,RGB(255,255,255),.15):fill,4);strokeRound(dc,box,RGB(255,255,255),4,1,30);continue;}
    if(down || hot)fillRound(dc,box,down?cAccentPress:cHover,4);
    strokeRound(dc,box,hot?cSoft:cEdge,4,1);
    paintIcon(dc,k==9?L"\uE790":L"\uEF3C",box,14,cText);
  }
  UiDC mapping(dc);
  panel(dc,{r.left+303,r.top+42,r.left+304,r.top+62},cMuted);
}
const wchar_t *choiceDescription(int id){
  if(id==112){
    static std::wstring text;
    text=source.empty()?L"Taken from the wallpaper on your desktop.":L"Taken from the wallpaper on your desktop: "+displayName(source)+L".";
    return text.c_str();
  }
  if(id==113 || id==121)return L"";
  if(id==114)return L"Opens Litely in the tray when you sign in, so your wallpaper plays right away.";
  if(id==115)return L"Once a day, Litely asks GitHub for its newest version number. No personal information is sent.";
  if(id==111)return batteryCopyFailed?L"Couldn't make the 30 fps copy of this video.":
                                      L"On battery, plays a 30 fps copy of wallpapers above 30 fps. The copy is made once, in the background.";
  return id==103?L"Keeps video memory for 5 minutes after windows cover the desktop, so it resumes instantly.":
         id==104?L"Releases video memory as soon as windows cover the desktop. Resuming takes a moment longer.":
                 L"Whenever Windows Energy Saver is on, plugged in or on battery, shows a still and releases video memory.";
}
LRESULT CALLBACK libraryProc(HWND w, UINT message, WPARAM a, LPARAM b) {
  try {
    switch (message) {
    case WM_CREATE: {
      libraryDpi=GetDpiForWindow(w);
      uiBrush = CreateSolidBrush(cWindow);
      uiFont =
          CreateFont(-16, 0, 0, 0, 400, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0,
                     0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
      auto control = [&](const wchar_t *cls, const wchar_t *text, DWORD style,
                         int id) {
        HWND c =
            CreateWindowEx(0,cls, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
                         0, 0, 0, 0, w, (HMENU)(INT_PTR)id, instance, nullptr);
        SetWindowSubclass(c,uiButtonProc,1,0);
        SendMessage(c, WM_SETFONT, (WPARAM)uiFont, TRUE);
        return c;
      };
      libraryList = libraryScroll = CreateWindowEx(0, L"LitelyScroll", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                                   0, 0, 0, 0, w, (HMENU)(INT_PTR)100, instance, nullptr);
      {
        auto file = (folder / L"settings.ini").wstring();
        sideLast = std::clamp((int)GetPrivateProfileIntW(L"wallpaper", L"libraryWidth", 236, file.c_str()), 236, 4000);
        sideFull = GetPrivateProfileIntW(L"wallpaper", L"libraryFull", 0, file.c_str()) != 0;
        sideWidth = sideLast;
      }
      loadAccent();
      refreshAccent();
      control(L"BUTTON", L"Add video", BS_OWNERDRAW, 101);
      control(L"BUTTON", L"Set wallpaper", BS_OWNERDRAW, 102);
      control(L"BUTTON", L"Smooth resume", BS_AUTORADIOBUTTON | WS_GROUP, 103);
      control(L"BUTTON", L"Maximum savings", BS_AUTORADIOBUTTON, 104);
      control(L"BUTTON", coverTitle(coverPercent).c_str(), BS_PUSHBUTTON | WS_GROUP, 121);
      control(L"BUTTON", L"Pause when Energy Saver is on",
              BS_AUTOCHECKBOX | WS_GROUP, 105);
      control(L"BUTTON", L"30 fps on battery", BS_AUTOCHECKBOX, 111);
      control(L"BUTTON", L"Match wallpaper", BS_AUTORADIOBUTTON | WS_GROUP, 112);
      control(L"BUTTON", L"Choose a color", BS_AUTORADIOBUTTON, 113);
      control(L"BUTTON", L"Start with Windows", BS_AUTOCHECKBOX | WS_GROUP, 114);
      control(L"BUTTON", L"Check for updates", BS_AUTOCHECKBOX | WS_GROUP, 115);
      control(L"BUTTON", L"Remove", BS_OWNERDRAW, 109);
      control(L"BUTTON", L"Update", BS_OWNERDRAW, 116);
      control(L"BUTTON", L"What's new", BS_OWNERDRAW, 117);
      control(L"BUTTON", L"Cancel", BS_OWNERDRAW, 118);
      control(L"BUTTON", L"Check now", BS_OWNERDRAW, 119);
      control(L"BUTTON", L"Litely on GitHub", BS_OWNERDRAW, 120);
      control(L"BUTTON", L"Settings", BS_OWNERDRAW, 106);
      control(L"BUTTON", L"Tray menu", BS_OWNERDRAW, 108);
      control(L"BUTTON", L"Library", BS_OWNERDRAW, 107);
      placeList();
      SetTimer(w, 1, 1000, nullptr);
      return 0;
    }
    // While the user drags an edge, paint the way the panel animation does, then once more at full quality.
    case WM_ENTERSIZEMOVE:
      liveResize=true;resizedLive=false;fastDraw=true;
      return 0;
    case WM_EXITSIZEMOVE:
      liveResize=false;
      logResize();
      if(!sideAnimating && !splitDrag){
        fastDraw=false;releaseCanvases();
        if(resizedLive)RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
      }
      return 0;
    case WM_SIZE: {
      ResizeTimer timing{&resizeLayouts};
      if(a==SIZE_MINIMIZED)return 0;
      resizedLive=resizedLive || liveResize;
      // A resize stream starves the animation's timer, so each resize also advances it.
      if(sideAnimating && !sideStepping){stepSide(w);return 0;}
      int cw=dip(LOWORD(b)),ch=dip(HIWORD(b));
      // One batched move without copying old pixels, so neighbours can't carry each other's stale bits.
      HDWP batch=BeginDeferWindowPos(10);
      // Most controls keep their place while the width changes; moving them anyway costs milliseconds per resize.
      auto move=[&](HWND child,int x,int y,int span,int tall){
        RECT now;GetWindowRect(child,&now);MapWindowPoints(nullptr,w,(POINT*)&now,2);
        if(now.left==px(x) && now.top==px(y) && now.right-now.left==px(span) && now.bottom-now.top==px(std::max(0,tall)))return;
        if(batch)batch=DeferWindowPos(batch,child,nullptr,px(x),px(y),px(span),px(std::max(0,tall)),SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOREDRAW);
      };
      if(sideFull)sideWidth=cw-14;
      else if(!sideAnimating && !splitDrag)sideWidth=std::clamp(sideWidth,236,std::max(236,cw-500));
      mainOff=sideFull || cw-sideWidth<(sideAnimating || splitDrag?330:486);
      // Too narrow for the preview: the Library glides over it, and hands it back once there is room again.
      if(!sideAnimating && !splitDrag && !settingsPage){
        bool shown=IsWindowVisible(w)!=0;
        if(!sideFull && cw-sideWidth<486){
          sideLast=sideWidth;autoFull=true;
          if(shown)animateSide(cw-14,true);
          else{sideFull=mainOff=true;sideWidth=cw-14;}
        }else if(sideFull && autoFull && cw-236>=510){
          autoFull=false;
          if(shown)animateSide(std::min(sideLast,cw-500),false);
          else{sideFull=mainOff=false;sideWidth=std::min(sideLast,cw-500);}
        }
      }
      bool grid=gridMode();
      int hero=heroBottom(cw,ch);
      move(libraryScroll,12,122,sideWidth-24,grid?ch-186:ch-226);
      move(GetDlgItem(w,101),sideWidth-126,78,114,36);
      if(grid){move(GetDlgItem(w,106),12,ch-48,96,36);move(GetDlgItem(w,108),114,ch-48,110,36);}
      else{move(GetDlgItem(w,106),12,ch-92,sideWidth-24,36);move(GetDlgItem(w,108),12,ch-50,sideWidth-24,36);}
      const wchar_t *caption=actionCaption();
      int actionWidth=!wcscmp(caption,L"Set wallpaper")?128:!wcscmp(caption,L"Resume")?96:88;
      move(GetDlgItem(w,102),cw-28-actionWidth,sideFull?ch-46:hero+18,actionWidth,32);
      // At full width, Remove sits left of Add video and acts on the selected tile.
      if(sideFull)move(GetDlgItem(w,109),sideWidth-228,78,96,36);
      else move(GetDlgItem(w,109),cw-28-actionWidth-108,hero+18,100,32);
      move(GetDlgItem(w,107),sideWidth+18,80,104,32);
      layoutSettings(cw);
      settingsTarget=std::clamp(settingsTarget,0.,(double)settingsLimit(ch));
      settingsOffset=std::clamp(settingsOffset,0.,(double)settingsLimit(ch));
      // Hidden Settings rows are placed when Settings opens, not on every resize.
      if(settingsPage)placeSettings(w,cw);
      {
        auto strip=banner(cw);
        const std::pair<int,RECT> parts[]={{116,strip.primary},{117,strip.link},{118,strip.cancel}};
        for(auto &part:parts){
          HWND button=GetDlgItem(w,part.first);RECT box=part.second;
          bool show=strip.shown && box.right>box.left;
          if(show)move(button,box.left,box.top,box.right-box.left,box.bottom-box.top);
          if(part.first==116 && strip.action){wchar_t now[32]{};GetWindowText(button,now,32);if(wcscmp(now,strip.action))SetWindowText(button,strip.action);}
          // The style bit, not IsWindowVisible: while the Library is still opening, no child counts as visible.
          if(!!(GetWindowLongPtr(button,GWL_STYLE)&WS_VISIBLE)!=show)ShowWindow(button,show?SW_SHOWNA:SW_HIDE);
        }
        EnableWindow(GetDlgItem(w,118),!updates.cancel);
      }
      if(batch)EndDeferWindowPos(batch);
      clipSettings();
      RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
      return 0;
    }
    case WM_DPICHANGED:{
      libraryDpi=HIWORD(a);
      placeList();
      RECT suggested=*(RECT*)b;
      SetWindowPos(w,nullptr,suggested.left,suggested.top,suggested.right-suggested.left,suggested.bottom-suggested.top,SWP_NOZORDER|SWP_NOACTIVATE);
      return 0;
    }
    case WM_CLOSE:
      DestroyWindow(w);
      return 0;
    case WM_GETMINMAXINFO:
      ((MINMAXINFO *)b)->ptMinTrackSize = {px(720), px(627)};
      return 0;
    case WM_SHOWWINDOW:
      if (a) {
        lastSample = 0;
        SetTimer(w, 1, 1000, nullptr);
      } else
        KillTimer(w, 1);
      break;
    case WM_MOUSEWHEEL:
      if (settingsPage) {
        scrollSettings(settingsTarget - GET_WHEEL_DELTA_WPARAM(a) / 120. * 96);
        return 0;
      }
      break;
    case WM_TIMER:
      if(a==OptimizeAfterUpdate){
        scanLibrary(w);
        return 0;
      }
      if (a == 8) {
        auto now = Clock::now();
        double gap = settingsTarget - settingsOffset, step = 1 - std::exp(-std::chrono::duration<double, std::milli>(now - settingsTick).count() / 55);
        settingsTick = now;
        if (std::abs(gap) < .5) {
          settingsOffset = settingsTarget;
          KillTimer(w, 8);
          settingsMoving = false;
        } else
          settingsOffset += gap * step;
        showSettingsOffset(w);
        if(!settingsMoving)releaseCanvases();
        DwmFlush();
        return 0;
      }
      if (a == 5) {
        stepSide(w);
        UpdateWindow(w);
        // Wait for the compositor, so each frame lands on a screen refresh.
        DwmFlush();
        return 0;
      }
      if (a == 7) {
        barFade = (float)std::min(1., std::chrono::duration<double, std::milli>(Clock::now() - barStart).count() / 220);
        if (barFade >= 1)
          KillTimer(w, 7);
        RECT bar;GetClientRect(w, &bar);bar.top = bar.bottom - px(60);
        InvalidateRect(w, &bar, FALSE);
        InvalidateRect(GetDlgItem(w, 102), nullptr, FALSE);
        InvalidateRect(GetDlgItem(w, 109), nullptr, FALSE);
        return 0;
      }
      if (a == 6) {
        if (!playbackBusy()) {
          KillTimer(w, 6);
          updateActionLabel();
        }
        InvalidateRect(GetDlgItem(w, 102), nullptr, FALSE);
        return 0;
      }
      if (a == 3 && !posterPending) {
        KillTimer(w, 3);
        loadPreview();
      }
      // Sampled even while minimized or on Settings, because the tray shows the estimate.
      if (a == 1 && (IsIconic(w) || settingsPage))
        sampleStats();
      if (a == 1 && settingsPage && !IsIconic(w)) {
        RECT client;GetClientRect(w,&client);
        auto card=updateCard(dip(client.right),(int)std::lround(settingsOffset));
        RECT dirty{px(card.card.left),px(card.card.top),px(card.link.left),px(card.card.bottom)};
        InvalidateRect(w,&dirty,FALSE);
      }
      if (a == 1 && !IsIconic(w)) {
        static fs::path shownSource;static bool shownPaused=false,shownSaver=false,shownGone=false;
        if(!previewingAccent())refreshAccent();
        if(shownSource!=source || shownPaused!=paused || shownSaver!=batteryOverride || shownGone!=sourceGone){
          shownSource=source;shownPaused=paused;shownSaver=batteryOverride;shownGone=sourceGone;InvalidateRect(libraryList,nullptr,FALSE);
        }
        if(!settingsPage){
          updateActionLabel();
          sampleStats();
          RECT dirty;GetClientRect(w,&dirty);
          if(sideFull){dirty.left=px(250);dirty.top=dirty.bottom-px(56);}
          else{dirty.left=px(sideWidth+28);dirty.top=px(heroBottom(dip(dirty.right),dip(dirty.bottom))+16);}
          if(playbackBusy())SetTimer(w,6,16,nullptr);
          InvalidateRect(w,&dirty,FALSE);
        }
      }
      if (a == 2) {
        // Advanced at most a frame per tick, so a busy moment (a new video opening) delays the fade instead of skipping it.
        auto now=std::chrono::steady_clock::now();
        switchProgress=std::min(1.f,switchProgress+std::min(std::chrono::duration<float>(now-switchStart).count(),1/30.f)/.2f);
        switchStart=now;
        float t=switchProgress;
        switchFade=1-(1-t)*(1-t)*(1-t);
        if(t>=1){switchFade=1;KillTimer(w,2);dropScaled(previewFrom);}
        // The picture, its title and the status line under it; the usage numbers don't belong to one video.
        RECT art;GetClientRect(w,&art);art.left=px(sideWidth+28);art.top=px(92);art.bottom=px(heroBottom(dip(art.right),dip(art.bottom))+52);art.right-=px(28);
        InvalidateRect(w,&art,FALSE);
      }
      return 0;
    case ShowWhatsNew:
      showWhatsNew(w);
      return 0;
    case PreviewReady:
      if(a==previewRequest){
        int i=selectedIndex();
        if(i>=0 && fs::exists(thumbnailPath(libraryFiles[i]))){
          rowImages[i]=readArtwork(artworkPath(libraryFiles[i]),true);dropRow(i);
          loadPreview();InvalidateRect(libraryList,nullptr,FALSE);
        }
      }
      return 0;
    case WM_SETCURSOR:
      if((HWND)a==w && (splitHot || splitDrag)){SetCursor(LoadCursor(nullptr,IDC_SIZEWE));return TRUE;}
      if((HWND)a==w && titleHot){SetCursor(LoadCursor(nullptr,IDC_HAND));return TRUE;}
      break;
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:{
      POINT at{dip(GET_X_LPARAM(b)),dip(GET_Y_LPARAM(b))};
      if(splitDrag && message==WM_MOUSEMOVE){
        int moved=at.x-splitStartX;
        if(std::abs(moved)>3)splitMoved=true;
        if(splitMoved){
          // The panel follows the cursor; the preview fades as it runs out of room.
          int wanted=splitStartWidth+moved;
          previewOpacity=previewRoom(wanted);
          applySide(wanted,false);
          UpdateWindow(w);
        }
        return 0;
      }
      RECT size;GetClientRect(w,&size);int cw=dip(size.right),ch=dip(size.bottom);
      if(settingsDragging && message==WM_MOUSEMOVE){
        RECT thumb=settingsThumb(cw,ch);int view=ch-settingsTop,tall=thumb.bottom-thumb.top,limit=settingsLimit(ch);
        if(view>tall){
          settingsTarget=settingsOffset=std::clamp((double)(at.y-settingsGrab-settingsTop)*limit/(view-tall),0.,(double)limit);
          showSettingsOffset(w);
        }
        return 0;
      }
      bool bar=message==WM_MOUSEMOVE && overSettingsBar(at,cw,ch);
      if(bar!=settingsBarHot){settingsBarHot=bar;RECT strip{size.right-px(14),px(settingsTop),size.right,size.bottom};InvalidateRect(w,&strip,FALSE);}
      bool edge=message==WM_MOUSEMOVE && overSplit(at);
      if(edge!=splitHot){splitHot=edge;RECT grip{px(sideWidth-12),0,px(sideWidth+12),px(4000)};InvalidateRect(w,&grip,FALSE);}
      bool hot=message==WM_MOUSEMOVE && !settingsPage && !mainOff && selectedIndex()>=0 && PtInRect(&titleBox,at);
      if(message==WM_MOUSEMOVE){TRACKMOUSEEVENT leave{sizeof leave,TME_LEAVE,w,0};TrackMouseEvent(&leave);}
      if(hot!=titleHot){
        titleHot=hot;
        RECT dirty{px(titleBox.left)-2,px(titleBox.top)-2,px(titleBox.right)+2,px(titleBox.bottom)+2};
        InvalidateRect(w,&dirty,FALSE);
      }
      return 0;
    }
    case WM_LBUTTONDOWN:{
      POINT press{dip(GET_X_LPARAM(b)),dip(GET_Y_LPARAM(b))};
      RECT size;GetClientRect(w,&size);int cw=dip(size.right),ch=dip(size.bottom);
      if(overSettingsBar(press,cw,ch)){
        RECT thumb=settingsThumb(cw,ch);
        if(press.y>=thumb.top && press.y<thumb.bottom){
          // Dragging moves Settings with the pointer, with no easing.
          KillTimer(w,8);settingsTarget=settingsOffset;
          settingsDragging=settingsMoving=true;settingsGrab=press.y-thumb.top;SetCapture(w);
          RECT strip{size.right-px(14),px(settingsTop),size.right,size.bottom};InvalidateRect(w,&strip,FALSE);
        }else scrollSettings(settingsTarget+(press.y<thumb.top?-1:1)*(ch-settingsTop-48));
        return 0;
      }
      if(overSplit(press) && !sideAnimating){
        splitDrag=true;splitMoved=false;splitStartX=press.x;splitStartWidth=sideWidth;fastDraw=true;
        SetCapture(w);
      }
      return 0;
    }
    case WM_CAPTURECHANGED:
      if(settingsDragging){
        settingsDragging=settingsMoving=false;releaseCanvases();
        RECT size;GetClientRect(w,&size);RECT strip{size.right-px(14),px(settingsTop),size.right,size.bottom};InvalidateRect(w,&strip,FALSE);
        return 0;
      }
      if(splitDrag || fastDraw){splitDrag=fastDraw=false;releaseCanvases();RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);}
      return 0;
    case WM_LBUTTONUP:{
      if(settingsDragging){ReleaseCapture();return 0;}
      POINT click{dip(GET_X_LPARAM(b)),dip(GET_Y_LPARAM(b))};
      if(splitDrag){
        bool moved=splitMoved;
        autoFull=false;
        ReleaseCapture();
        RECT client;GetClientRect(w,&client);int cw=dip(client.right);
        if(!moved)toggleSide();
        else if(cw-sideWidth<500){
          // Released where the preview has no room: finish the way the drag was going.
          if(sideWidth>splitStartWidth){
            if(splitStartWidth<=cw-500)sideLast=splitStartWidth;
            animateSide(cw-14,true);
          }else{
            sideLast=cw-500;
            animateSide(cw-500,false);
          }
        }else{
          sideLast=sideWidth;previewOpacity=1;
          applySide(sideWidth,false);
          saveSide();
        }
        return 0;
      }
      if(!settingsPage && !mainOff && PtInRect(&titleBox,click))SendMessage(w,WM_COMMAND,110,0);
      return 0;
    }
    case WM_COMMAND: {
      int id = LOWORD(a);
      if (id == 100 && HIWORD(a) == 9) {
        // A click on a grid tile puts that wallpaper on the desktop; one already there is left alone.
        int i = selectedIndex();
        if (i < 0 || !_wcsicmp(libraryFiles[i].c_str(), source.c_str()))
          return 0;
        id = 102;
      }
      if (id == 100 && HIWORD(a) == LBN_SELCHANGE){
        setUiPage(false);loadPreview();
      }
      if (id == 106 || id == 107)
        setUiPage(id == 106);
      if(id==108){
        RECT button;GetWindowRect(GetDlgItem(w,108),&button);
        POINT anchor{button.left,button.top};
        menu(&anchor);return 0;
      }
      if(id==109){
        int i=selectedIndex();
        if(i<0 || applyingPause)return 0;
        auto name=displayName(libraryFiles[i]);removeCopy=isPlaybackCopy(libraryFiles[i]);
        if(DialogBoxParam(instance,MAKEINTRESOURCE(310),w,removeProc,(LPARAM)name.c_str())!=IDOK)return 0;
        auto removed=libraryFiles[i];libraryFiles.erase(libraryFiles.begin()+i);
        try{saveLibrary();}catch(...){libraryFiles.insert(libraryFiles.begin()+i,removed);throw;}
        bool wasOn=!_wcsicmp(removed.c_str(),source.c_str());
        if(wasOn){closePlayer();paused=true;freezePending=posterPending=false;position=0;source.clear();saveState();updateBatteryCopy();status(L"Litely - no wallpaper selected");}
        deleteMadeFiles(removed);
        // The video that takes the removed wallpaper's place in the list goes on the desktop instead.
        if(wasOn && !libraryFiles.empty()){
          auto next=libraryFiles[std::min<size_t>(i,libraryFiles.size()-1)];
          if(fs::exists(next)){SetTimer(w,6,16,nullptr);activateSource(next);if(posterPending)SetTimer(w,3,1000,nullptr);}
        }
        ++previewRequest;fillList();updateActionLabel();return 0;
      }
      if(id==110 || (id==100 && HIWORD(a)==LBN_DBLCLK)){
        int i=selectedIndex();
        if(i>=0){
          auto name=displayName(libraryFiles[i]);
          if(DialogBoxParam(instance,MAKEINTRESOURCE(200),w,renameProc,(LPARAM)name.c_str())==1){
            fillList();selectedRow=i;scrollReveal(i,false);InvalidateRect(libraryList,nullptr,FALSE);loadPreview();
          }
        }
        return 0;
      }
      if (id == 101) {
        auto samples = samplesFolder();
        auto added = importVideo(w, samples.empty() ? nullptr : samples.c_str());
        if (!added.empty()) {
          setUiPage(false);
          addLibrary(added);
          saveLibrary();
          fillList(fs::weakly_canonical(added));
        }
      }

      if (id == 102) {
        SetTimer(w, 6, 16, nullptr);
        int i = selectedIndex();
        if (i >= 0) {
          if (!fs::exists(libraryFiles[i])) {
            tellMissing(w, libraryFiles[i]);
            return 0;
          }
          if (!_wcsicmp(libraryFiles[i].c_str(), source.c_str()))
            toggle();
          else
            activateSource(libraryFiles[i]);
          updateActionLabel();InvalidateRect(libraryList,nullptr,FALSE);
          if(posterPending)SetTimer(w, 3, 1000, nullptr);
        }
      }
      if (id == 112 || id == 113) {
        accentMode = id == 113;
        saveAccent();
        refreshAccent();
        for (int choice : {112, 113})
          InvalidateRect(GetDlgItem(w, choice), nullptr, FALSE);
        int action = std::exchange(colorAction, 0);
        if (id == 113 && action == 1)
          openColorPanel(accentPick);
        else if (id == 113 && action == 2)
          startEyedropper();
        return 0;
      }
      if (id == 103 || id == 104) {
        SendMessage(controller, WM_COMMAND,
                    id == 104 ? MaximumSavings : SmoothResume, 0);
        SendMessage(GetDlgItem(w,103),BM_SETCHECK,!maximumSavings,0);
        SendMessage(GetDlgItem(w,104),BM_SETCHECK,maximumSavings,0);
        for(int choice:{103,104})InvalidateRect(GetDlgItem(w,choice),nullptr,FALSE);
        return 0;
      }
      if (id == 111) {
        batteryFps = SendMessage(GetDlgItem(w, 111), BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (!WritePrivateProfileString(L"wallpaper", L"batteryFps", batteryFps ? L"1" : L"0",
                                       (folder / L"settings.ini").c_str()))
          throw E_FAIL;
        batteryCopyFailed = false;
        updateBatteryCopy();
        updatePlayFile();
        refreshSettings();
        return 0;
      }
      if (id == 114) {
        bool on = SendMessage(GetDlgItem(w, 114), BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (!setStartWithWindows(on)) {
          SendMessage(GetDlgItem(w, 114), BM_SETCHECK, on ? BST_UNCHECKED : BST_CHECKED, 0);
          MessageBox(w, L"Windows didn't allow Litely to change its startup setting.", L"Litely", MB_ICONERROR);
        }
        InvalidateRect(GetDlgItem(w, 114), nullptr, FALSE);
        return 0;
      }
      if (id == 115) {
        updates.enabled = SendMessage(GetDlgItem(w, 115), BM_GETCHECK, 0, 0) == BST_CHECKED;
        saveUpdateSetting(L"check", updates.enabled ? L"1" : L"0");
        if (updates.enabled)
          checkForUpdate();
        refreshUpdateUi();
        return 0;
      }
      if (id == 116) {
        updatePrimary();
        return 0;
      }
      if (id == 117 || id == 120) {
        ShellExecuteW(nullptr, L"open", id == 117 ? updates.found.page.c_str() : repoPage, nullptr, nullptr, SW_SHOWNORMAL);
        return 0;
      }
      if (id == 118) {
        updates.cancel = true;
        refreshUpdateUi();
        return 0;
      }
      if (id == 119) {
        if (updates.step == UpdateFound || updates.step == UpdateFailed)
          updatePrimary();
        else
          checkForUpdate();
        refreshUpdateUi();
        return 0;
      }
      if (id == 105) {
        batteryRule =
            SendMessage(GetDlgItem(w, 105), BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (!WritePrivateProfileString(L"wallpaper", L"batteryRule",
                                       batteryRule ? L"1" : L"0",
                                       (folder / L"settings.ini").c_str()))
          throw E_FAIL;
        updateBattery();return 0;
      }
      InvalidateRect(w, nullptr, FALSE);
      return 0;
    }
    case WM_NOTIFY: {
      auto header=reinterpret_cast<NMHDR*>(b);
      if(header->code!=NM_CUSTOMDRAW || (header->idFrom<111 || header->idFrom>115) && (header->idFrom<103 || header->idFrom>105) && header->idFrom!=121)break;
      auto &draw=*reinterpret_cast<NMCUSTOMDRAW*>(b);
      if(draw.dwDrawStage!=CDDS_PREPAINT)return CDRF_DODEFAULT;
      RECT bounds;GetClientRect(header->hwndFrom,&bounds);
      int id=(int)header->idFrom,cut=settingsCut[id];
      RECT full{0,0,bounds.right,bounds.bottom+cut};
      wchar_t label[128];GetWindowText(header->hwndFrom,label,128);
      int shown=coverDrag?coverDrag:coverPercent;
      if(id==121)wcscpy_s(label,coverTitle(shown).c_str());
      bool checked=SendMessage(header->hwndFrom,BM_GETCHECK,0,0)==BST_CHECKED,hot=hovered(header->hwndFrom);
      bool focus=(draw.uItemState&CDIS_FOCUS) && keyboardCues(header->hwndFrom);
      const wchar_t *description=choiceDescription(id);
      // A finished row is kept and copied while Settings scrolls; anything it shows changing redraws it.
      std::wstring key=std::to_wstring(full.right)+L"|"+std::to_wstring(full.bottom)+L"|"+std::to_wstring(libraryDpi)+L"|"+
                       std::to_wstring(checked)+std::to_wstring(hot)+std::to_wstring(focus)+L"|"+std::to_wstring(cAccent)+L"|"+
                       std::to_wstring(accentMode)+L"|"+std::to_wstring(accentPick)+L"|"+std::to_wstring(accentCustom)+L"|"+(id==113?std::to_wstring(swatchHot)+L","+std::to_wstring(swatchDown):id==121?std::to_wstring(coverDrag):L"")+L"|"+label+L"|"+description;
      auto &kept=settingsRowCache[id];
      HDC dc=CreateCompatibleDC(draw.hdc);
      if(!kept.bitmap || kept.key!=key){
        if(kept.bitmap)DeleteObject(kept.bitmap);
        kept={CreateCompatibleBitmap(draw.hdc,full.right,full.bottom),key};
        auto old=SelectObject(dc,kept.bitmap);
        if(id==121)drawCoverSlider(dc,units(full),shown,hot,coverDrag!=0,focus);
        else drawChoice(dc,units(full),label,description,checked,id==105 || id==111 || id==114 || id==115,true,hot,focus,cWindow);
        if(id==113)drawSwatches(dc,units(full));
        SelectObject(dc,old);
      }
      auto old=SelectObject(dc,kept.bitmap);
      BitBlt(draw.hdc,0,0,bounds.right,bounds.bottom,dc,0,cut,SRCCOPY);
      SelectObject(dc,old);DeleteDC(dc);
      return CDRF_SKIPDEFAULT;
    }
    case WM_DRAWITEM:{
      auto d=(DRAWITEMSTRUCT*)b;
      if(d->CtlID==100 && d->itemID==(UINT)-1)return TRUE;
      HDC target=d->hDC;
      RECT bounds=d->rcItem;
      int widthPx=bounds.right-bounds.left,heightPx=bounds.bottom-bounds.top;
      auto shifted=settingsCut.find(int(d->CtlID));
      int cut=shifted==settingsCut.end()?0:shifted->second;
      HDC buffer=CreateCompatibleDC(target);
      HBITMAP bitmap=CreateCompatibleBitmap(target,widthPx,heightPx+cut);
      if(!buffer || !bitmap){if(buffer)DeleteDC(buffer);if(bitmap)DeleteObject(bitmap);return FALSE;}
      auto old=SelectObject(buffer,bitmap);
      RECT r{0,0,dip(widthPx),dip(heightPx+cut)};
      {
        int id=d->CtlID;
        const wchar_t *glyph=id==101?L"\uE710":id==106?L"":id==108?L"":id==107?L"":id==109?L"":nullptr;
        bool sidebar=id==101 || id==106 || id==108 || (id==109 && sideFull);
        COLORREF background=sidebar?cSidebar:id>=116 && id<=118?cRaised:cWindow;
        bool link=id==101 || id==117 || id==120,cardPrimary=id==119 && (updates.step==UpdateFound || updates.step==UpdateDownloading || updates.step==UpdateInstalling);
        ButtonStyle style{id==102 || id==116 || cardPrimary,background,glyph,(id==106 || id==108) && !gridMode(),link?cAccent:CLR_INVALID,(id==109 && !sideFull) || id==118 || (id==119 && !cardPrimary)};
        style.selected=id==106 && settingsPage;drawButton(buffer,*d,r,style);
        float fade=id==102 || id==109?(sideFull?barFade:previewOpacity):1;
        if(id==102 && playbackBusy()){
          // While the player switches between playing and paused, a turning arc stands in for the label.
          bool off=(d->itemState&ODS_DISABLED)!=0;
          fillRound(buffer,r,off?cAccentOff:cAccent,7);
          Smooth smooth(buffer);
          Gdiplus::Pen pen(gdip(off?cSoft:cInk),fpx(2));
          pen.SetStartCap(Gdiplus::LineCapRound);pen.SetEndCap(Gdiplus::LineCapRound);
          int cx=(r.left+r.right)/2,cy=(r.top+r.bottom)/2;
          smooth.g.DrawArc(&pen,frect({cx-8,cy-8,cx+8,cy+8}),(float)(GetTickCount64()%800)*.45f,270);
        }
        if(fade<.999f){
          // Fade toward the background by laying a translucent sheet of it over the finished button.
          HDC sheet=CreateCompatibleDC(target);HBITMAP pixel=CreateCompatibleBitmap(target,1,1);
          auto previous=SelectObject(sheet,pixel);SetPixel(sheet,0,0,background);
          BLENDFUNCTION cover{AC_SRC_OVER,0,(BYTE)(255*(1-fade)),0};
          GdiAlphaBlend(buffer,0,0,widthPx,heightPx,sheet,0,0,1,1,cover);
          SelectObject(sheet,previous);DeleteObject(pixel);DeleteDC(sheet);
        }
      }
      BitBlt(target,bounds.left,bounds.top,widthPx,heightPx,buffer,0,cut,SRCCOPY);
      SelectObject(buffer,old);DeleteObject(bitmap);DeleteDC(buffer);
      return TRUE;
    }
    case WM_CTLCOLORLISTBOX:
      SetDCBrushColor((HDC)a,cSidebar);
      return (LRESULT)GetStockObject(DC_BRUSH);
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
      SetTextColor((HDC)a, cText);
      SetBkColor((HDC)a, cWindow);
      return (LRESULT)uiBrush;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      ResizeTimer timing{&resizePaints};
      PAINTSTRUCT ps;
      HDC screen = BeginPaint(w, &ps);
      RECT r;
      GetClientRect(w, &r);
      HDC dc = CreateCompatibleDC(screen);
      bool owned;HBITMAP buffer = canvasFor(1, screen, r.right, r.bottom, owned);
      auto old = SelectObject(dc, buffer);
      IntersectClipRect(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right, ps.rcPaint.bottom);
      RECT pixels=r;r=units(r);
      {UiDC mapping(dc);
      FillRect(dc, &r, uiBrush);
      panel(dc,{0,65,sideWidth,r.bottom},cSidebar);
      panel(dc,{0,64,r.right,65},cLine);
      panel(dc,{sideWidth-1,65,sideWidth,r.bottom},cLine);
      panel(dc,{24,r.bottom-(gridMode()?60:102),sideFull?r.right-28:sideWidth-24,r.bottom-(gridMode()?59:101)},cLine);
      }
      // A Settings scroll step repaints only its column, so the header and the Library panel are skipped then.
      bool header=ps.rcPaint.top<px(65),side=ps.rcPaint.left<px(sideWidth+8);
      if(header)DrawIconEx(dc,px(23),px(16),LoadIcon(instance,MAKEINTRESOURCE(IDI_LITELY)),px(32),px(32),0,nullptr,DI_NORMAL);
      if(header)paintText(dc,L"Litely",{67,16,236,48},20,cText,FW_SEMIBOLD,DT_LEFT|DT_VCENTER|DT_SINGLELINE,displayFace(),true);
      if(auto strip=header?banner(r.right):Banner{};strip.shown){
        fillRound(dc,strip.pill,cRaised,8);strokeRound(dc,strip.pill,cLine,8,1);
        if(strip.icon.right>strip.icon.left)paintIcon(dc,strip.glyph,strip.icon,14,strip.tint,strip.text,14,FW_NORMAL,TextOptical);
        paintText(dc,strip.label,strip.text,14,cText,FW_NORMAL,DT_LEFT|DT_VCENTER|DT_SINGLELINE,nullptr,true);
        if(updates.step==UpdateDownloading){
          fillRound(dc,strip.bar,cLine,2);
          if(updates.percent>0){RECT done=strip.bar;done.right=done.left+std::max(4,int((strip.bar.right-strip.bar.left)*updates.percent/100));fillRound(dc,done,cAccent,2);}
        }
      }
      if(side)paintText(dc,L"Library",{24,80,120,112},14,cText,FW_SEMIBOLD,DT_LEFT|DT_VCENTER|DT_SINGLELINE,nullptr,true);
      if(side){
        int middle=(65+r.bottom)/2;bool lit=splitHot || splitDrag;
        RECT grip{sideWidth-8,middle-24,sideWidth+8,middle+24};
        fillRound(dc,grip,lit?cSelected:cRaised,8);
        strokeRound(dc,grip,lit?cSelectedLine:cLine,8,1);
        paintIcon(dc,sideFull?L"":L"",grip,10,lit?cAccent:cSoft);
      }
      int left=sideWidth+28,right=r.right-28;
      if(sideFull){
        // With the preview hidden, playback state and usage fade in and sit in the bottom bar beside the action button.
        int y=r.bottom-48,edge=r.right-28;
        const wchar_t *caption=actionCaption();
        edge-=(!wcscmp(caption,L"Set wallpaper")?128:!wcscmp(caption,L"Resume")?96:88)+22;
        for(int k=2;k>=0;k--){
          const auto &value=k==0?cpuValue:k==1?ramValue:gpuValue;
          const wchar_t *name=k==0?L"CPU":k==1?L"RAM":L"Video memory";
          // A figure that would run into the Settings and Tray menu buttons is left out, with the ones before it.
          if(edge-measureText(value,14,FW_SEMIBOLD)-6-measureText(name,12,FW_NORMAL)<262)break;
          int used=paintText(dc,value,{edge-120,y,edge,y+36},14,mixColor(cWindow,cText,barFade),FW_SEMIBOLD,DT_RIGHT|DT_VCENTER|DT_SINGLELINE,nullptr,true);
          int label=paintText(dc,name,{edge-used-116,y,edge-used-6,y+36},12,mixColor(cWindow,cSmall,barFade),FW_NORMAL,DT_RIGHT|DT_VCENTER|DT_SINGLELINE,nullptr,true);
          edge-=used+6+label+22;
        }
        if(!source.empty() && edge>330){
          bool playing=!paused && !batteryOverride && !covered && !sourceGone;
          const wchar_t *state=batteryOverride?L"Paused for Energy Saver":paused?L"Paused":sourceGone?L"Video not found":covered?L"Desktop covered":L"Playing";
          int used=paintText(dc,state,{262,y,edge,y+36},14,mixColor(cWindow,cSoft,barFade),FW_NORMAL,DT_VCENTER|DT_SINGLELINE,nullptr,true);
          paintText(dc,displayName(source),{262+used+8,y,edge,y+36},14,playing?mixColor(cWindow,cAccent,barFade):cMuted,FW_SEMIBOLD,DT_VCENTER|DT_SINGLELINE,nullptr,true);
        }
      }else if(settingsPage){
        int o=(int)std::lround(settingsOffset),saved=SaveDC(dc);
        IntersectClipRect(dc,0,px(settingsTop),pixels.right,pixels.bottom);
        paintText(dc,L"Settings",{left,118-o,right,158-o},28,cText,FW_SEMIBOLD);
        auto &l=settingsRows;
        const wchar_t *headings[5]={L"Performance",L"Battery",L"Appearance",L"Startup",L"Updates"};
        for(int k=0;k<5;k++)paintText(dc,headings[k],{left,l.heading[k]-o,right,l.heading[k]+20-o},14,cText,FW_SEMIBOLD,DT_LEFT|DT_VCENTER|DT_SINGLELINE);
        paintText(dc,playbackPath.empty()?L"Playback starts with the next wallpaper":playbackPath,{left+120,l.heading[0]-o,right,l.heading[0]+20-o},14,cMuted,FW_NORMAL,DT_RIGHT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
        paintText(dc,L"Accent color for buttons, highlights and selection",{left+120,l.heading[2]-o,right,l.heading[2]+20-o},14,cMuted,FW_NORMAL,DT_RIGHT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
        auto card=updateCard(r.right,o);
        strokeRound(dc,card.card,cLine,8,1);
        RECT words{card.card.left+16,card.card.top,card.link.left-12,card.card.bottom};
        paintText(dc,L"Litely "+versionText(ownVersion()),{words.left,words.top+16,words.right,words.top+36},14,cText,FW_SEMIBOLD,DT_LEFT|DT_VCENTER|DT_SINGLELINE);
        paintText(dc,card.status,{words.left,words.top+38,words.right,words.bottom-16},14,card.tint,FW_NORMAL,DT_LEFT|DT_WORDBREAK);
        RestoreDC(dc,saved);
        if(RECT thumb=settingsThumb(r.right,r.bottom);thumb.bottom>thumb.top){
          bool wide=settingsBarHot || settingsDragging;
          fillRound(dc,{r.right-(wide?11:10),thumb.top+2,r.right-(wide?5:6),thumb.bottom-2},wide?cEdge:cLine,wide?3.f:2.f);
        }
      }else if(mainOff){
      }else{
        int i=selectedIndex();
        int hero=heroBottom(r.right,r.bottom);
        RECT art{left,92,right,hero};
        {UiDC mapping(dc);panel(dc,art,cRaised);}
        RECT damage=units(ps.rcPaint),hit{};
        if(previewImage && IntersectRect(&hit,&art,&damage)){
          if(fastDraw && !quickPreview.bitmap){
            UINT iw=previewImage->GetWidth(),ih=previewImage->GetHeight(),sw=std::min(iw,960u),sh=std::max(1u,ih*sw/std::max(1u,iw));
            Gdiplus::Bitmap quick(sw,sh,PixelFormat32bppPARGB);
            Gdiplus::Graphics g(&quick);g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            g.DrawImage(previewImage.get(),0,0,sw,sh);
            quickPreview.wide=int(sw);quickPreview.tall=int(sh);
            quick.GetHBITMAP(Gdiplus::Color(255,38,40,54),&quickPreview.bitmap);
          }
          if(fastDraw && quickPreview.bitmap){
            DeviceDC devicePixels(dc);
            RECT box{px(art.left),px(art.top),px(art.right),px(art.bottom)};
            double bw=box.right-box.left,bh=box.bottom-box.top,iw=quickPreview.wide,ih=quickPreview.tall,scale=std::max(bw/iw,bh/ih);
            int sw=(int)(bw/scale),sh=(int)(bh/scale);
            HDC image=CreateCompatibleDC(dc);auto before=SelectObject(image,quickPreview.bitmap);
            BLENDFUNCTION blend{AC_SRC_OVER,0,(BYTE)(255*previewOpacity),0};
            GdiAlphaBlend(dc,box.left,box.top,box.right-box.left,box.bottom-box.top,image,(int)(iw-sw)/2,(int)(ih-sh)/2,sw,sh,blend);
            SelectObject(image,before);DeleteDC(image);
          }else{
            // Scaled once per picture and size, so each fade step is two quick copies instead of a full rescale.
            RECT box{px(art.left),px(art.top),px(art.right),px(art.bottom)};
            int wide=box.right-box.left,tall=box.bottom-box.top;
            if(previewScaled.of!=previewImage.get() || previewScaled.wide!=wide || previewScaled.tall!=tall){
              dropScaled(previewScaled);
              HDC scaled=CreateCompatibleDC(dc);
              previewScaled={CreateCompatibleBitmap(dc,wide,tall),previewImage.get(),wide,tall};
              auto before=SelectObject(scaled,previewScaled.bitmap);
              {DpiScope unscaled(96);drawCover(scaled,previewImage.get(),{-1,-1,wide+1,tall+1});}
              SelectObject(scaled,before);DeleteDC(scaled);
            }
            DeviceDC devicePixels(dc);
            HDC image=CreateCompatibleDC(dc);
            bool under=switchFade<1 && previewFrom.bitmap && previewFrom.wide==wide && previewFrom.tall==tall;
            auto before=SelectObject(image,under?previewFrom.bitmap:previewScaled.bitmap);
            if(under){
              BLENDFUNCTION below{AC_SRC_OVER,0,(BYTE)(255*previewOpacity),0};
              GdiAlphaBlend(dc,box.left,box.top,wide,tall,image,0,0,wide,tall,below);
              SelectObject(image,previewScaled.bitmap);
            }
            BLENDFUNCTION blend{AC_SRC_OVER,0,(BYTE)(255*previewOpacity*(under?switchFade:1)),0};
            GdiAlphaBlend(dc,box.left,box.top,wide,tall,image,0,0,wide,tall,blend);
            SelectObject(image,before);DeleteDC(image);
          }
          shadePreview(dc,{art.left,art.bottom-120,art.right,art.bottom});
        }else if(switchFade<1 && previewFrom.bitmap && IntersectRect(&hit,&art,&damage)){
          DeviceDC devicePixels(dc);
          HDC image=CreateCompatibleDC(dc);auto before=SelectObject(image,previewFrom.bitmap);
          BLENDFUNCTION fading{AC_SRC_OVER,0,(BYTE)(255*previewOpacity*(1-switchFade)),0};
          GdiAlphaBlend(dc,px(art.left),px(art.top),previewFrom.wide,previewFrom.tall,image,0,0,previewFrom.wide,previewFrom.tall,fading);
          SelectObject(image,before);DeleteDC(image);
        }
        if(i<0)paintIcon(dc,L"",{art.left,art.top,art.right,art.bottom-70},40,mixColor(cWindow,cMuted,previewOpacity));
        {
          // Masks the whole-pixel box the panel and picture fill, so no column is left past the rounded edge.
          Smooth smooth(dc);
          Gdiplus::RectF box((float)px(art.left),(float)px(art.top),(float)(px(art.right)-px(art.left)),(float)(px(art.bottom)-px(art.top)));
          Gdiplus::GraphicsPath path(Gdiplus::FillModeAlternate);path.AddRectangle(box);roundPath(path,box,fpx(8));
          Gdiplus::SolidBrush brush(gdip(cWindow));smooth.g.FillPath(&brush,&path);
        }
        float words=previewOpacity*(.4f+.6f*switchFade);
        std::wstring details=i>=0?videoDetails[i]+(isPlaybackCopy(libraryFiles[i])?L" · Playback copy":L" · Original file"):L"Use Add video to import a video";
        std::wstring name=i>=0?displayName(libraryFiles[i]):L"Add your first wallpaper";
        paintText(dc,details,{left+24,hero-80,right-24,hero-60},14,mixColor(cRaised,RGB(227,222,233),words));
        RECT nameBox{left+24,hero-56,right-60,hero-16};
        if(i>=0){
          HDC measure=CreateCompatibleDC(dc);
          int nameWidth=paintText(measure,name,{0,0,0,0},28,mixColor(cWindow,cText,words),FW_SEMIBOLD,DT_CALCRECT|DT_SINGLELINE);
          DeleteDC(measure);
          titleBox={left+12,hero-60,std::min(left+24+nameWidth,(int)nameBox.right)+44,hero-12};
          if(titleHot){
            fillRound(dc,titleBox,RGB(255,255,255),4,22);
            strokeRound(dc,titleBox,RGB(255,255,255),4,1,120);
            paintIcon(dc,L"",{titleBox.right-36,titleBox.top,titleBox.right-12,titleBox.bottom},16,mixColor(cWindow,cText,words),nameBox,28,FW_SEMIBOLD,TextTop);
          }
        }else titleBox={};
        paintText(dc,name,nameBox,28,mixColor(cWindow,cText,words),FW_SEMIBOLD);
        bool active=i>=0 && !_wcsicmp(libraryFiles[i].c_str(),source.c_str());
        bool playing=active && !paused && !batteryOverride && !covered && !sourceGone;
        const wchar_t *state=i<0?L"":!active?L"Not on desktop":batteryOverride?L"Paused for Energy Saver":paused?L"Paused":
                            sourceGone?L"Video not found":covered?L"Desktop covered":playingFile!=source && playingFile==playFile()?L"Playing · 30 fps on battery":L"Playing";
        const wchar_t *glyph=i<0?L"":!active?L"":playing?L"":L"";
        paintIcon(dc,glyph,{left,hero+16,left+16,hero+52},14,playing?mixColor(cWindow,cAccent,words):cSoft,{left+24,hero+16,right,hero+52},14,FW_NORMAL,TextOptical);
        paintText(dc,state,{left+24,hero+16,right-(!wcscmp(actionCaption(),L"Set wallpaper")?128:!wcscmp(actionCaption(),L"Resume")?96:88)-124,hero+52},14,mixColor(cWindow,cSoft,words),FW_NORMAL,DT_VCENTER|DT_SINGLELINE,nullptr,true);
        int divider=hero+68;
        {UiDC mapping(dc);panel(dc,{left,divider,right,divider+1},cLine);}
        int headingEnd=left+paintText(dc,L"Litely usage",{left,divider+16,right,divider+36},14,mixColor(cWindow,cText,previewOpacity),FW_SEMIBOLD,DT_LEFT|DT_VCENTER|DT_SINGLELINE,nullptr,true);
        if(!source.empty())
          paintText(dc,L"·  "+displayName(source),{headingEnd+8,divider+16,right,divider+36},14,mixColor(cWindow,cMuted,previewOpacity),FW_NORMAL,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS,nullptr,true);
        int col=(right-left)/3;
        // One wording for all three columns: the long one only when every column fits it.
        const wchar_t *without=L" without this window";
        for(int k=0;k<3;k++)
          if(!closedValues[k].empty() && paintText(dc,closedValues[k]+without,{0,0,0,0},12,0,FW_NORMAL,DT_CALCRECT|DT_SINGLELINE)>col-(k?30:12)){
            without=L" if closed";break;
          }
        for(int k=0;k<3;k++){
          int x=left+col*k;
          if(k){UiDC mapping(dc);panel(dc,{x-1,divider+48,x,divider+112},cLine);x+=16;}
          paintText(dc,k==0?L"CPU":k==1?L"RAM":L"Video memory",{x,divider+48,right,divider+64},12,mixColor(cWindow,cSmall,previewOpacity));
          const auto &value=k==0?cpuValue:k==1?ramValue:gpuValue;
          size_t space=value.find(L' ');
          int end=x+paintText(dc,value.substr(0,space),{x,divider+66,right,divider+94},20,mixColor(cWindow,cText,previewOpacity),FW_SEMIBOLD,DT_LEFT|DT_TOP|DT_SINGLELINE,textFace());
          if(space!=std::wstring::npos)
            paintText(dc,value.substr(space+1),{end+4,divider+74,right,divider+90},12,mixColor(cWindow,cSmall,previewOpacity));
          paintText(dc,closedValues[k].empty()?L"":closedValues[k]+without,{x,divider+96,left+col*(k+1)-12,divider+112},12,mixColor(cWindow,cSoft,previewOpacity),FW_NORMAL,DT_LEFT|DT_TOP|DT_SINGLELINE|DT_END_ELLIPSIS);
        }
        paintText(dc,savingsText,{left,divider+124,right,divider+156},12,mixColor(cWindow,cSmall,previewOpacity),FW_NORMAL,DT_LEFT|DT_WORDBREAK);
      }
      BitBlt(screen, 0, 0, pixels.right, pixels.bottom, dc, 0, 0, SRCCOPY);
      SelectObject(dc, old);
      if (owned)
        DeleteObject(buffer);
      DeleteDC(dc);
      EndPaint(w, &ps);
      return 0;
    }
    case WM_DESTROY:
      stopLibraryScan(w);
      ++previewRequest;
      hoveredRow=-1;
      libraryFiles.clear();
      nameCache.clear();
      previewImage.reset();
      dropScaled(previewScaled);dropScaled(previewFrom);
      rowImages.clear();
      videoDetails.clear();
      DeleteObject(uiFont);
      DeleteObject(uiBrush);
      uiFont = nullptr;
      uiBrush = nullptr;
      libraryWindow = nullptr;
      closeTileMenu();
      releaseCanvases();dropSettingsRows();
      libraryList = libraryScroll = nullptr;
      lift.clear();
      lifting = false;
      selectedRow = -1;
      sideAnimating = splitDrag = false;
      clearRowCache();
      scrollOffset = scrollTarget = 0;
      freeDrawingCaches();
      Gdiplus::GdiplusShutdown(graphicsToken);
      trimMemory();
      closedSince=GetTickCount64();closedCPU=cpuSeconds();
      return 0;
    }
  } catch (HRESULT error) {
    wchar_t text[160];
    swprintf_s(text, L"Litely could not complete that action (0x%08X).", unsigned(error));
    MessageBox(w, text, L"Litely", MB_OK | MB_ICONERROR);
  } catch (const std::exception &error) {
    wchar_t text[400];
    swprintf_s(text, L"Litely could not complete that action.\n%hs", error.what());
    MessageBox(w, text, L"Litely", MB_OK | MB_ICONERROR);
  } catch (...) {
    MessageBox(w, L"Litely could not complete that action.", L"Litely", MB_OK | MB_ICONERROR);
  }
  return DefWindowProc(w, message, a, b);
}
void openLibrary(bool settings = false) {
  if (libraryWindow) {
    ShowWindow(libraryWindow, SW_RESTORE);
    SetForegroundWindow(libraryWindow);
    setUiPage(settings);
    return;
  }
  double cpu,ram,gpu;closedUsage(cpu,ram,gpu);
  closedRAM=ram;libraryExtraRAM=-1;libraryOpenedAt=GetTickCount64();
  closedValues[0].clear();withoutCPU=-1;
  withoutWindow(cpu,ram,gpu);
  libraryFiles.clear();
  auto path = folder / L"library.txt";
  for (auto &saved : savedLibrary())
    addLibrary(saved);
  addLibrary(source);
  wchar_t exe[32768];
  GetModuleFileName(nullptr, exe, 32768);
  auto samples = fs::path(exe).parent_path() / L"wallpapers";
  if (!fs::exists(path) && fs::exists(samples))
    for (auto &file : fs::directory_iterator(samples))
      if (isVideoFile(file.path()) && !needsCopy(file.path()))
        addLibrary(file.path());
  saveLibrary();
  Gdiplus::GdiplusStartupInput input;
  check(Gdiplus::GdiplusStartup(&graphicsToken, &input, nullptr) == Gdiplus::Ok
            ? S_OK
            : E_FAIL);
  WNDCLASS wc{};
  wc.hInstance = instance;
  wc.lpfnWndProc = libraryProc;
  wc.lpszClassName = L"LitelyLibrary";
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hIcon = LoadIcon(instance, MAKEINTRESOURCE(IDI_LITELY));
  RegisterClass(&wc);
  {
    WNDCLASS scroller{};
    scroller.hInstance = instance;
    scroller.lpfnWndProc = scrollProc;
    scroller.style = CS_DBLCLKS;
    scroller.hCursor = LoadCursor(nullptr, IDC_ARROW);
    scroller.lpszClassName = L"LitelyScroll";
    RegisterClass(&scroller);
    scroller.lpfnWndProc = tileMenuProc;
    scroller.style = 0;
    scroller.lpszClassName = L"LitelyMenu";
    RegisterClass(&scroller);
  }
  libraryDpi=GetDpiForSystem();
  RECT work{};SystemParametersInfo(SPI_GETWORKAREA,0,&work,0);
  libraryWindow =
      CreateWindowEx(WS_EX_CONTROLPARENT, wc.lpszClassName, L"Litely",
                     WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, std::min<int>(px(1060),work.right-work.left),
                     std::min<int>(px(720),work.bottom-work.top), nullptr, nullptr, instance, nullptr);
  RECT client{};GetClientRect(libraryWindow,&client);
  SendMessage(libraryWindow,WM_SIZE,SIZE_RESTORED,MAKELPARAM(client.right,client.bottom));
  themeWindow(libraryWindow);
  fillList();
  // A sample left from the last time the Library was open would average over the time it was closed.
  lastSample=0;
  sampleStats();
  setUiPage(settings);
  // Cloaked until its first paint reaches the screen, so it never flashes as an empty white window.
  BOOL cloak=TRUE;DwmSetWindowAttribute(libraryWindow,DWMWA_CLOAK,&cloak,sizeof cloak);
  SetWindowPos(libraryWindow,nullptr,0,0,0,0,SWP_NOSIZE|SWP_NOMOVE|SWP_NOZORDER|SWP_SHOWWINDOW);
  RedrawWindow(libraryWindow,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
  DwmFlush();
  cloak=FALSE;DwmSetWindowAttribute(libraryWindow,DWMWA_CLOAK,&cloak,sizeof cloak);
  SetForegroundWindow(libraryWindow);
  if(whatsNewPending)PostMessage(libraryWindow,ShowWhatsNew,0,0);
}
