#pragma once
// Settings › Choose a color: the custom color panel and the screen eyedropper.

void hsvFromColor(COLORREF c,double &h,double &s,double &v){
  double r=GetRValue(c)/255.,g=GetGValue(c)/255.,b=GetBValue(c)/255.;
  double high=std::max({r,g,b}),low=std::min({r,g,b}),chroma=high-low;
  v=high;s=high>0?chroma/high:0;
  if(chroma<=0)return;
  h=high==r?std::fmod((g-b)/chroma+6,6.):high==g?(b-r)/chroma+2:(r-g)/chroma+4;
  h/=6;
}
COLORREF hsvColor(double h,double s,double v){
  double k=std::fmod(h,1.)*6,c=v*s,x=c*(1-std::fabs(std::fmod(k,2.)-1)),m=v-c,r=0,g=0,b=0;
  int part=(int)k;
  if(part==0){r=c;g=x;}else if(part==1){r=x;g=c;}else if(part==2){g=c;b=x;}
  else if(part==3){g=x;b=c;}else if(part==4){r=x;b=c;}else{r=c;b=x;}
  return RGB(std::lround((r+m)*255),std::lround((g+m)*255),std::lround((b+m)*255));
}
std::wstring hexText(COLORREF c){
  wchar_t text[8];swprintf_s(text,L"#%02X%02X%02X",GetRValue(c),GetGValue(c),GetBValue(c));
  return text;
}

struct ColorPanel{
  HWND window=nullptr,hex=nullptr,rgb[3]{};
  HFONT font=nullptr;
  double h=0,s=0,v=1;
  int drag=0;
  bool kept=false,typing=false,dropping=false;
  HBITMAP field=nullptr;int fieldHue=-1,fieldW=0,fieldH=0;
} colorPanel;
constexpr int panelWide=330,panelTall=400;
constexpr RECT fieldBox{16,16,314,184},hueBox{16,198,314,210},chipBox{16,225,60,255},hexBox{70,224,272,256};
RECT rgbBox(int k){return {16+k*102,266,110+k*102,298};}
COLORREF panelRaw(){return hsvColor(colorPanel.h,colorPanel.s,colorPanel.v);}

bool previewingAccent(){return colorPanel.window!=nullptr;}
void previewAccent(COLORREF c){
  setAccent(c);
  clearRowCache();
  if(libraryWindow)RedrawWindow(libraryWindow,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
  // The text boxes don't use the accent, and repainting them would flash their text.
  if(colorPanel.window){
    InvalidateRect(colorPanel.window,nullptr,FALSE);
    for(int id:{11,12,13})InvalidateRect(GetDlgItem(colorPanel.window,id),nullptr,FALSE);
  }
}
void showAccentChoice(){
  if(!libraryWindow)return;
  SendMessage(GetDlgItem(libraryWindow,112),BM_SETCHECK,accentMode?BST_UNCHECKED:BST_CHECKED,0);
  SendMessage(GetDlgItem(libraryWindow,113),BM_SETCHECK,accentMode?BST_CHECKED:BST_UNCHECKED,0);
  for(int id:{112,113})InvalidateRect(GetDlgItem(libraryWindow,id),nullptr,FALSE);
}
void restoreAccentChoice(){
  accentMode=accentBefore.mode;accentPick=accentBefore.pick;
  saveAccent();refreshAccent();showAccentChoice();
}
// Keeps the panel's color as the custom color, or puts back the choice from before it opened.
void closeColorPanel(bool keep){
  if(!colorPanel.window)return;
  colorPanel.kept=true;
  if(keep){
    accentCustom=readableAccent(panelRaw());saveCustomAccent();
    accentMode=1;accentPick=accentCustom;saveAccent();refreshAccent();showAccentChoice();
  }else restoreAccentChoice();
  DestroyWindow(colorPanel.window);
}
// Shows the color in every text box but the one being typed in (10 is Hex, 14 to 16 are R, G and B).
void setPanelColor(COLORREF c,int typedIn=0){
  double h=colorPanel.h;
  hsvFromColor(c,h,colorPanel.s,colorPanel.v);
  if(colorPanel.s>0)colorPanel.h=h;
  // Only text that changed is set, so the boxes don't redraw on every drag step.
  auto show=[](HWND box,const std::wstring &text){
    wchar_t now[16]{};if(box && (GetWindowText(box,now,16),text!=now))SetWindowText(box,text.c_str());
  };
  colorPanel.typing=true;
  if(typedIn!=10)show(colorPanel.hex,hexText(c));
  int parts[3]={GetRValue(c),GetGValue(c),GetBValue(c)};
  for(int k=0;k<3;k++)if(typedIn!=14+k)show(colorPanel.rgb[k],std::to_wstring(parts[k]));
  colorPanel.typing=false;
  previewAccent(readableAccent(c));
}
void drawField(HDC dc){
  int w=px(fieldBox.right)-px(fieldBox.left),h=px(fieldBox.bottom)-px(fieldBox.top);
  int hue=(int)std::lround(colorPanel.h*3600);
  if(!colorPanel.field || colorPanel.fieldHue!=hue || colorPanel.fieldW!=w || colorPanel.fieldH!=h){
    if(colorPanel.field)DeleteObject(colorPanel.field);
    BITMAPINFO info{{sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB}};void *bits=nullptr;
    colorPanel.field=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!colorPanel.field)return;
    auto pixel=static_cast<UINT32*>(bits);
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
      COLORREF c=hsvColor(colorPanel.h,x/(double)std::max(1,w-1),1-y/(double)std::max(1,h-1));
      pixel[y*w+x]=GetRValue(c)<<16|GetGValue(c)<<8|GetBValue(c);
    }
    colorPanel.fieldHue=hue;colorPanel.fieldW=w;colorPanel.fieldH=h;
  }
  HDC image=CreateCompatibleDC(dc);auto before=SelectObject(image,colorPanel.field);
  {DeviceDC devicePixels(dc);BitBlt(dc,px(fieldBox.left),px(fieldBox.top),w,h,image,0,0,SRCCOPY);}
  SelectObject(image,before);DeleteDC(image);
  roundCorners(dc,fieldBox,4,cRaised);
}
void drawHueBar(HDC dc){
  Smooth smooth(dc);auto box=frect(hueBox);
  Gdiplus::GraphicsPath path;roundPath(path,box,fpx(6));
  Gdiplus::LinearGradientBrush brush(Gdiplus::PointF(box.X,0),Gdiplus::PointF(box.GetRight(),0),Gdiplus::Color(255,255,0,0),Gdiplus::Color(255,255,0,0));
  Gdiplus::Color stops[7];Gdiplus::REAL places[7];
  for(int k=0;k<7;k++){COLORREF c=hsvColor(k/6.,1,1);stops[k]=gdip(c);places[k]=k/6.f;}
  brush.SetInterpolationColors(stops,places,7);
  smooth.g.FillPath(&brush,&path);
}
void drawKnob(HDC dc,float x,float y,float radius,COLORREF fill){
  Smooth smooth(dc);
  Gdiplus::RectF ring(fpx(x-radius),fpx(y-radius),fpx(radius*2),fpx(radius*2));
  Gdiplus::SolidBrush inside(gdip(fill));smooth.g.FillEllipse(&inside,ring);
  Gdiplus::Pen white(Gdiplus::Color(255,255,255,255),fpx(2));smooth.g.DrawEllipse(&white,ring);
  ring.Inflate(fpx(1.5f),fpx(1.5f));
  Gdiplus::Pen shade(Gdiplus::Color(110,0,0,0),fpx(1));smooth.g.DrawEllipse(&shade,ring);
}
void paintColorPanel(HDC dc,RECT r){
  fillRect(dc,r,cRaised);
  drawField(dc);
  drawHueBar(dc);
  COLORREF raw=panelRaw(),shown=readableAccent(raw);
  drawKnob(dc,fieldBox.left+(float)colorPanel.s*(fieldBox.right-fieldBox.left),fieldBox.top+(1-(float)colorPanel.v)*(fieldBox.bottom-fieldBox.top),7,raw);
  drawKnob(dc,hueBox.left+(float)colorPanel.h*(hueBox.right-hueBox.left),(hueBox.top+hueBox.bottom)/2.f,8,hsvColor(colorPanel.h,1,1));
  {
    // One rounded shape split down the middle, so the two halves share smooth edges.
    Smooth smooth(dc);auto box=frect(chipBox);Gdiplus::GraphicsPath path;roundPath(path,box,fpx(4));
    Gdiplus::LinearGradientBrush brush(Gdiplus::PointF(box.X-1,0),Gdiplus::PointF(box.GetRight()+1,0),Gdiplus::Color(),Gdiplus::Color());
    Gdiplus::Color stops[4]={gdip(accentBefore.mode?accentBefore.pick:autoAccent()),gdip(accentBefore.mode?accentBefore.pick:autoAccent()),gdip(shown),gdip(shown)};
    Gdiplus::REAL places[4]={0,.5f,.5f,1};
    brush.SetInterpolationColors(stops,places,4);smooth.g.FillPath(&brush,&path);
  }
  strokeRound(dc,chipBox,RGB(255,255,255),4,1,30);
  fillRound(dc,hexBox,cWindow,4);strokeRound(dc,hexBox,GetFocus()==colorPanel.hex?cAccent:cLine,4,1);
  paintText(dc,L"Hex",{hexBox.left+12,hexBox.top,hexBox.left+44,hexBox.bottom},14,cMuted,FW_NORMAL,DT_LEFT|DT_VCENTER|DT_SINGLELINE,nullptr,true);
  for(int k=0;k<3;k++){
    RECT box=rgbBox(k);
    fillRound(dc,box,cWindow,4);strokeRound(dc,box,GetFocus()==colorPanel.rgb[k]?cAccent:cLine,4,1);
    paintText(dc,k==0?L"R":k==1?L"G":L"B",{box.left+12,box.top,box.left+32,box.bottom},14,cMuted,FW_NORMAL,DT_LEFT|DT_VCENTER|DT_SINGLELINE,nullptr,true);
  }
  paintText(dc,shown!=raw?L"Lightened a little so button text stays readable.":L"Buttons and highlights change as you pick.",
            {16,308,314,340},12,cSmall,FW_NORMAL,DT_LEFT|DT_WORDBREAK);
}
void pickAt(POINT p){
  double x=dip(p.x),y=dip(p.y);
  if(colorPanel.drag==1){
    colorPanel.s=std::clamp((x-fieldBox.left)/(fieldBox.right-fieldBox.left),0.,1.);
    colorPanel.v=1-std::clamp((y-fieldBox.top)/(fieldBox.bottom-fieldBox.top),0.,1.);
  }else colorPanel.h=std::clamp((x-hueBox.left)/(hueBox.right-hueBox.left),0.,.9999);
  setPanelColor(panelRaw());
}
LRESULT CALLBACK hexProc(HWND w,UINT m,WPARAM a,LPARAM b,UINT_PTR,DWORD_PTR){
  if(m==WM_KEYDOWN && (a==VK_RETURN || a==VK_ESCAPE)){closeColorPanel(a==VK_RETURN);return 0;}
  if(m==WM_CHAR && (a==VK_RETURN || a==VK_ESCAPE))return 0;
  if(m==WM_SETFOCUS || m==WM_KILLFOCUS)InvalidateRect(GetParent(w),nullptr,FALSE);
  return DefSubclassProc(w,m,a,b);
}
LRESULT CALLBACK colorPanelProc(HWND w,UINT m,WPARAM a,LPARAM b){
  switch(m){
  case WM_ERASEBKGND:return 1;
  case WM_PAINT:{
    PAINTSTRUCT ps;HDC screen=BeginPaint(w,&ps);
    RECT r;GetClientRect(w,&r);
    HDC dc=CreateCompatibleDC(screen);HBITMAP buffer=CreateCompatibleBitmap(screen,r.right,r.bottom);
    auto old=SelectObject(dc,buffer);
    paintColorPanel(dc,units(r));
    BitBlt(screen,0,0,r.right,r.bottom,dc,0,0,SRCCOPY);
    SelectObject(dc,old);DeleteObject(buffer);DeleteDC(dc);
    EndPaint(w,&ps);return 0;
  }
  case WM_LBUTTONDOWN:{
    POINT p{GET_X_LPARAM(b),GET_Y_LPARAM(b)},at{dip(p.x),dip(p.y)};
    RECT field=fieldBox,hue=hueBox;InflateRect(&hue,0,6);
    colorPanel.drag=PtInRect(&field,at)?1:PtInRect(&hue,at)?2:0;
    if(colorPanel.drag){SetCapture(w);pickAt(p);}
    return 0;
  }
  case WM_MOUSEMOVE:if(colorPanel.drag)pickAt({GET_X_LPARAM(b),GET_Y_LPARAM(b)});return 0;
  case WM_LBUTTONUP:if(colorPanel.drag){colorPanel.drag=0;ReleaseCapture();}return 0;
  case WM_CAPTURECHANGED:colorPanel.drag=0;return 0;
  case WM_KEYDOWN:if(a==VK_ESCAPE)closeColorPanel(false);else if(a==VK_RETURN)closeColorPanel(true);return 0;
  case WM_ACTIVATE:
    if(LOWORD(a)==WA_INACTIVE && !colorPanel.dropping && !colorPanel.kept)PostMessage(w,WM_APP,0,0);
    return 0;
  case WM_APP:if(GetActiveWindow()!=w && !colorPanel.dropping)closeColorPanel(false);return 0;
  case WM_COMMAND:
    if(LOWORD(a)==10 && HIWORD(a)==EN_CHANGE && !colorPanel.typing){
      wchar_t text[16]{};GetWindowText(colorPanel.hex,text,16);
      const wchar_t *digits=text[0]==L'#'?text+1:text;unsigned value=0;wchar_t extra=0;
      if(wcslen(digits)==6 && swscanf_s(digits,L"%6x%c",&value,&extra,1)==1)
        {setPanelColor(RGB(value>>16&255,value>>8&255,value&255),10);InvalidateRect(w,nullptr,FALSE);}
    }else if(LOWORD(a)>=14 && LOWORD(a)<=16 && HIWORD(a)==EN_CHANGE && !colorPanel.typing){
      int parts[3];
      for(int k=0;k<3;k++){
        wchar_t text[8]{};GetWindowText(colorPanel.rgb[k],text,8);
        parts[k]=*text?_wtoi(text):-1;
        if(parts[k]<0 || parts[k]>255)return 0;
      }
      setPanelColor(RGB(parts[0],parts[1],parts[2]),LOWORD(a));InvalidateRect(w,nullptr,FALSE);
    }else if(LOWORD(a)==11)closeColorPanel(true);
    else if(LOWORD(a)==12)closeColorPanel(false);
    else if(LOWORD(a)==13)startEyedropper();
    return 0;
  case WM_CTLCOLOREDIT:
    SetTextColor((HDC)a,cText);SetBkColor((HDC)a,cWindow);
    return (LRESULT)windowBrush();
  case WM_DRAWITEM:{
    auto d=(DRAWITEMSTRUCT*)b;
    int wide=d->rcItem.right-d->rcItem.left,tall=d->rcItem.bottom-d->rcItem.top;
    HDC dc=CreateCompatibleDC(d->hDC);HBITMAP bitmap=CreateCompatibleBitmap(d->hDC,wide,tall);
    auto old=SelectObject(dc,bitmap);
    RECT r{0,0,dip(wide),dip(tall)};
    if(d->CtlID==13){
      bool down=(d->itemState&ODS_SELECTED)!=0,hot=hovered(d->hwndItem);
      fillRect(dc,r,cRaised);
      if(down || hot)fillRound(dc,r,down?cAccentPress:cHover,4);
      strokeRound(dc,r,cEdge,4,1);
      paintIcon(dc,L"",r,14,cText);
      if((d->itemState&ODS_FOCUS) && keyboardCues(d->hwndItem))focusRing(dc,r,4);
    }else drawButton(dc,*d,r,{d->CtlID==11,cRaised,nullptr,false,CLR_INVALID,d->CtlID==12});
    BitBlt(d->hDC,d->rcItem.left,d->rcItem.top,wide,tall,dc,0,0,SRCCOPY);
    SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);
    return TRUE;
  }
  case WM_DESTROY:
    if(!colorPanel.kept)restoreAccentChoice();
    if(colorPanel.field)DeleteObject(colorPanel.field);
    if(colorPanel.font)DeleteObject(colorPanel.font);
    colorPanel=ColorPanel{};
    if(libraryWindow)InvalidateRect(GetDlgItem(libraryWindow,113),nullptr,FALSE);
    return 0;
  }
  return DefWindowProc(w,m,a,b);
}
// Opens under the custom swatch, or above it when there is no room below.
void openColorPanel(COLORREF start){
  if(colorPanel.window){setPanelColor(start);ShowWindow(colorPanel.window,SW_SHOW);SetForegroundWindow(colorPanel.window);return;}
  static bool registered=false;
  if(!registered){
    WNDCLASS wc{};wc.hInstance=instance;wc.lpfnWndProc=colorPanelProc;wc.lpszClassName=L"LitelyColor";
    wc.hCursor=LoadCursor(nullptr,IDC_ARROW);RegisterClass(&wc);registered=true;
  }
  HWND row=GetDlgItem(libraryWindow,113);RECT rowBox;GetWindowRect(row,&rowBox);
  RECT swatch=swatchRect(9);
  int x=rowBox.left+px(swatch.left)-px(16),below=rowBox.top-settingsCut[113]+px(swatch.bottom)+px(10);
  MONITORINFO monitor{sizeof monitor};GetMonitorInfo(MonitorFromWindow(libraryWindow,MONITOR_DEFAULTTONEAREST),&monitor);
  RECT work=monitor.rcWork;
  int y=below+px(panelTall)<=work.bottom?below:rowBox.top-settingsCut[113]+px(swatch.top)-px(10)-px(panelTall);
  x=std::clamp(x,(int)work.left,(int)work.right-px(panelWide));y=std::clamp(y,(int)work.top,(int)work.bottom-px(panelTall));
  colorPanel.window=CreateWindowEx(WS_EX_TOOLWINDOW|WS_EX_CONTROLPARENT,L"LitelyColor",L"Custom color",WS_POPUP|WS_CLIPCHILDREN,
                                   x,y,px(panelWide),px(panelTall),libraryWindow,nullptr,instance,nullptr);
  HWND panel=colorPanel.window;
  if(!panel)return;
  int round=2;DwmSetWindowAttribute(panel,33,&round,sizeof round);
  COLORREF edge=cLine;DwmSetWindowAttribute(panel,34,&edge,sizeof edge);
  colorPanel.font=CreateFont(-px(14),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,textFace());
  colorPanel.hex=CreateWindowEx(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL|ES_UPPERCASE,
                                px(hexBox.left+44),px(hexBox.top+6),px(hexBox.right-hexBox.left-56),px(20),panel,(HMENU)10,instance,nullptr);
  SendMessage(colorPanel.hex,WM_SETFONT,(WPARAM)colorPanel.font,FALSE);
  SendMessage(colorPanel.hex,EM_SETLIMITTEXT,7,0);
  SendMessage(colorPanel.hex,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,0);
  SetWindowSubclass(colorPanel.hex,hexProc,0,0);
  auto addRgb=[&]{
    for(int k=0;k<3;k++){
      RECT box=rgbBox(k);
      colorPanel.rgb[k]=CreateWindowEx(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL|ES_NUMBER,
                                       px(box.left+32),px(box.top+6),px(box.right-box.left-44),px(20),panel,(HMENU)(INT_PTR)(14+k),instance,nullptr);
      SendMessage(colorPanel.rgb[k],WM_SETFONT,(WPARAM)colorPanel.font,FALSE);
      SendMessage(colorPanel.rgb[k],EM_SETLIMITTEXT,3,0);
      SendMessage(colorPanel.rgb[k],EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,0);
      SetWindowSubclass(colorPanel.rgb[k],hexProc,0,0);
    }
  };
  int useWide=measureText(L"Use color",14,FW_SEMIBOLD)+32,cancelWide=measureText(L"Cancel",14,FW_NORMAL)+32;
  struct{int id;const wchar_t *label;RECT box;} buttons[]={
    {13,L"Pick from screen",{282,224,314,256}},
    {12,L"Cancel",{314-useWide-8-cancelWide,352,314-useWide-8,384}},
    {11,L"Use color",{314-useWide,352,314,384}}};
  for(auto &button:buttons){
    if(button.id==12)addRgb();
    HWND control=CreateWindowEx(0,L"BUTTON",button.label,WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,px(button.box.left),px(button.box.top),
                                px(button.box.right-button.box.left),px(button.box.bottom-button.box.top),panel,(HMENU)(INT_PTR)button.id,instance,nullptr);
    SetWindowSubclass(control,uiButtonProc,0,0);
  }
  setPanelColor(start);
  ShowWindow(panel,SW_SHOW);
  SetForegroundWindow(panel);
  SetFocus(colorPanel.hex);SendMessage(colorPanel.hex,EM_SETSEL,0,-1);
}

// The eyedropper freezes a picture of every screen and shows a magnifier over it; a click takes that pixel.
struct Eyedropper{HWND window=nullptr;HBITMAP shot=nullptr;UINT32 *bits=nullptr;int wide=0,tall=0;POINT at{-1,-1};RECT drawn{};} dropper;
constexpr int loupeCells=9;
RECT loupeArea(POINT at){
  int cell=MulDiv(13,libraryDpi,96),size=cell*loupeCells,gap=px(18);
  RECT box{at.x+gap,at.y+gap,at.x+gap+size,at.y+gap+size+px(44)};
  if(box.right>dropper.wide)OffsetRect(&box,-(size+2*gap),0);
  if(box.bottom>dropper.tall)OffsetRect(&box,0,-(box.bottom-box.top+2*gap));
  InflateRect(&box,px(4),px(4));
  return box;
}
COLORREF shotPixel(int x,int y){
  x=std::clamp(x,0,dropper.wide-1);y=std::clamp(y,0,dropper.tall-1);
  UINT32 p=dropper.bits[y*dropper.wide+x];
  return RGB(p>>16&255,p>>8&255,p&255);
}
void paintLoupe(HDC dc,POINT origin){
  RECT box=loupeArea(dropper.at);InflateRect(&box,-px(4),-px(4));
  int cell=MulDiv(13,libraryDpi,96),size=cell*loupeCells;
  float left=(float)(box.left-origin.x),top=(float)(box.top-origin.y);
  {
    Gdiplus::Graphics g(dc);g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    Gdiplus::GraphicsPath circle;circle.AddEllipse(left,top,(float)size,(float)size);
    g.SetClip(&circle);
    for(int y=0;y<loupeCells;y++)for(int x=0;x<loupeCells;x++){
      Gdiplus::SolidBrush brush(gdip(shotPixel(dropper.at.x+x-loupeCells/2,dropper.at.y+y-loupeCells/2)));
      g.FillRectangle(&brush,left+x*cell,top+y*cell,(float)cell,(float)cell);
    }
    g.ResetClip();
    float middle=left+cell*(loupeCells/2);
    Gdiplus::Pen dark(Gdiplus::Color(160,0,0,0),(float)px(1)),light(Gdiplus::Color(255,255,255,255),(float)px(2));
    g.DrawRectangle(&dark,middle-px(1),top+cell*(loupeCells/2)-px(1),(float)cell+px(2),(float)cell+px(2));
    g.DrawRectangle(&light,middle,top+cell*(loupeCells/2),(float)cell,(float)cell);
    Gdiplus::Pen rim(Gdiplus::Color(255,245,243,250),(float)px(3));g.DrawEllipse(&rim,left,top,(float)size,(float)size);
    Gdiplus::Pen shade(Gdiplus::Color(120,0,0,0),(float)px(1));g.DrawEllipse(&shade,left-px(2),top-px(2),(float)size+px(4),(float)size+px(4));
  }
  COLORREF c=shotPixel(dropper.at.x,dropper.at.y);
  RECT chip{dip((int)left),dip((int)top+size)+8,dip((int)left+size),dip((int)top+size)+36};
  fillRound(dc,chip,cRaised,8);strokeRound(dc,chip,cLine,8,1);
  fillRound(dc,{chip.left+8,chip.top+7,chip.left+22,chip.top+21},c,4);
  paintText(dc,hexText(c),{chip.left+28,chip.top,chip.right-6,chip.bottom},14,cText,FW_NORMAL,DT_LEFT|DT_VCENTER|DT_SINGLELINE,nullptr,true);
}
void finishEyedropper(COLORREF picked){
  if(!dropper.window)return;
  HWND window=dropper.window;dropper.window=nullptr;
  DestroyWindow(window);
  if(dropper.shot)DeleteObject(dropper.shot);
  dropper=Eyedropper{};
  if(!libraryWindow)return;
  ShowWindow(libraryWindow,SW_SHOW);SetForegroundWindow(libraryWindow);
  colorPanel.dropping=false;
  if(picked!=CLR_INVALID)openColorPanel(picked);
  else if(colorPanel.window){ShowWindow(colorPanel.window,SW_SHOW);SetForegroundWindow(colorPanel.window);}
  else restoreAccentChoice();
}
LRESULT CALLBACK eyedropperProc(HWND w,UINT m,WPARAM a,LPARAM b){
  switch(m){
  case WM_TIMER:{
    KillTimer(w,1);
    int x=GetSystemMetrics(SM_XVIRTUALSCREEN),y=GetSystemMetrics(SM_YVIRTUALSCREEN);
    dropper.wide=GetSystemMetrics(SM_CXVIRTUALSCREEN);dropper.tall=GetSystemMetrics(SM_CYVIRTUALSCREEN);
    BITMAPINFO info{{sizeof(BITMAPINFOHEADER),dropper.wide,-dropper.tall,1,32,BI_RGB}};void *bits=nullptr;
    HDC screen=GetDC(nullptr);
    dropper.shot=CreateDIBSection(screen,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!dropper.shot){ReleaseDC(nullptr,screen);finishEyedropper(CLR_INVALID);return 0;}
    dropper.bits=static_cast<UINT32*>(bits);
    HDC image=CreateCompatibleDC(screen);auto old=SelectObject(image,dropper.shot);
    BitBlt(image,0,0,dropper.wide,dropper.tall,screen,x,y,SRCCOPY|CAPTUREBLT);
    SelectObject(image,old);DeleteDC(image);ReleaseDC(nullptr,screen);
    POINT cursor;GetCursorPos(&cursor);dropper.at={cursor.x-x,cursor.y-y};
    SetWindowPos(w,HWND_TOPMOST,x,y,dropper.wide,dropper.tall,SWP_SHOWWINDOW);
    SetForegroundWindow(w);SetFocus(w);SetCapture(w);
    return 0;
  }
  case WM_SETCURSOR:SetCursor(LoadCursor(nullptr,IDC_CROSS));return TRUE;
  case WM_ERASEBKGND:return 1;
  case WM_PAINT:{
    PAINTSTRUCT ps;HDC screen=BeginPaint(w,&ps);
    RECT area=ps.rcPaint;int wide=area.right-area.left,tall=area.bottom-area.top;
    if(dropper.shot && wide>0 && tall>0){
      HDC dc=CreateCompatibleDC(screen),image=CreateCompatibleDC(screen);
      HBITMAP buffer=CreateCompatibleBitmap(screen,wide,tall);
      auto old=SelectObject(dc,buffer),oldImage=SelectObject(image,dropper.shot);
      BitBlt(dc,0,0,wide,tall,image,area.left,area.top,SRCCOPY);
      RECT loupe=loupeArea(dropper.at),overlap;
      if(dropper.at.x>=0 && IntersectRect(&overlap,&loupe,&area)){
        paintLoupe(dc,{area.left,area.top});
      }
      BitBlt(screen,area.left,area.top,wide,tall,dc,0,0,SRCCOPY);
      SelectObject(image,oldImage);SelectObject(dc,old);DeleteObject(buffer);DeleteDC(image);DeleteDC(dc);
    }
    EndPaint(w,&ps);return 0;
  }
  case WM_MOUSEMOVE:{
    POINT at{GET_X_LPARAM(b),GET_Y_LPARAM(b)};
    if(at.x==dropper.at.x && at.y==dropper.at.y)return 0;
    RECT before=loupeArea(dropper.at);
    dropper.at=at;
    RECT after=loupeArea(at);
    InvalidateRect(w,&before,FALSE);InvalidateRect(w,&after,FALSE);
    return 0;
  }
  case WM_LBUTTONUP:if(dropper.bits)finishEyedropper(shotPixel(GET_X_LPARAM(b),GET_Y_LPARAM(b)));return 0;
  case WM_RBUTTONUP:finishEyedropper(CLR_INVALID);return 0;
  case WM_ACTIVATE:if(LOWORD(a)==WA_INACTIVE && dropper.bits)PostMessage(w,WM_APP,0,0);return 0;
  case WM_KEYDOWN:if(a==VK_ESCAPE)finishEyedropper(CLR_INVALID);return 0;
  case WM_CAPTURECHANGED:
  case WM_CANCELMODE:
    if(dropper.window==w && dropper.bits && (HWND)b!=w)PostMessage(w,WM_APP,0,0);
    return 0;
  case WM_APP:if(dropper.window==w)finishEyedropper(CLR_INVALID);return 0;
  }
  return DefWindowProc(w,m,a,b);
}
// The Library and the panel hide first, and a short wait lets them leave the screen before the picture is taken.
void startEyedropper(){
  if(dropper.window || !libraryWindow)return;
  static bool registered=false;
  if(!registered){
    WNDCLASS wc{};wc.hInstance=instance;wc.lpfnWndProc=eyedropperProc;wc.lpszClassName=L"LitelyEyedropper";
    RegisterClass(&wc);registered=true;
  }
  dropper.window=CreateWindowEx(WS_EX_TOOLWINDOW|WS_EX_TOPMOST,L"LitelyEyedropper",L"Pick a color",WS_POPUP,0,0,0,0,nullptr,nullptr,instance,nullptr);
  if(!dropper.window){restoreAccentChoice();return;}
  if(colorPanel.window){colorPanel.dropping=true;ShowWindow(colorPanel.window,SW_HIDE);}
  ShowWindow(libraryWindow,SW_HIDE);
  SetTimer(dropper.window,1,250,nullptr);
}
