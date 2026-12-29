// Unit checks for the QPainter-backed Gdiplus compatibility shim used by the
// shared HUD/map/screensaver painters. Runs under QT_QPA_PLATFORM=offscreen.
#include "qt/gdiplus_qt.hpp"

#include <QApplication>
#include <QImage>

#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

using namespace Gdiplus;

#define CHECK(test) do{if(!(test)){std::cerr<<"  CHECK failed at line "<<__LINE__<<": "<<#test<<std::endl;return false;}}while(false)

namespace {

std::uint32_t argbAt(const std::vector<std::uint32_t>& pixels,int width,int x,int y){
    return pixels[size_t(y)*width+x];
}

bool closeColor(std::uint32_t argb,int r,int g,int b,int a=255,int tolerance=2){
    const int pr=int((argb>>16)&0xff),pg=int((argb>>8)&0xff),pb=int(argb&0xff),pa=int(argb>>24);
    return std::abs(pr-r)<=tolerance && std::abs(pg-g)<=tolerance &&
           std::abs(pb-b)<=tolerance && std::abs(pa-a)<=tolerance;
}

bool testOwnedBitmapFillAndAlpha(){
    std::vector<std::uint32_t> pixels(32*32,0);
    Bitmap bitmap(32,32,32*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(pixels.data()));
    CHECK(bitmap.GetLastStatus()==Ok && bitmap.GetWidth()==32 && bitmap.GetHeight()==32);
    Graphics g(&bitmap);
    CHECK(g.GetLastStatus()==Ok);
    g.Clear(Color(255,6,10,18));
    CHECK(closeColor(argbAt(pixels,32,0,0),6,10,18));
    SolidBrush red(Color(128,255,0,0));
    g.FillRectangle(&red,RectF(4,4,8,8));
    // QPainter stores premultiplied ARGB32; alpha 128 over opaque red yields
    // the same blend as SourceOver in GDI+.
    const auto blended=argbAt(pixels,32,6,6);
    CHECK(int(blended>>24)==255);
    CHECK(int((blended>>16)&0xff)>=120);
    CHECK(int((blended>>8)&0xff)<=10);
    // Outside the fill remains the cleared color.
    CHECK(closeColor(argbAt(pixels,32,20,20),6,10,18));
    return true;
}

bool testExternalStorageWriteThrough(){
    QImage owned(24,24,QImage::Format_ARGB32_Premultiplied);
    owned.fill(Qt::transparent);
    {
        Bitmap bitmap(24,24,24*4,PixelFormat32bppPARGB,owned.bits());
        CHECK(!bitmap.ownsPixels());
        Graphics g(&bitmap);
        SolidBrush green(Color(255,0,200,80));
        g.FillRectangle(&green,RectF(2,3,10,12));
    }
    const QColor c=owned.pixelColor(5,5);
    CHECK(c.alpha()==255 && c.red()==0 && std::abs(c.green()-200)<=1 && std::abs(c.blue()-80)<=1);
    CHECK(owned.pixelColor(20,20).alpha()==0);
    return true;
}

bool testTransformsAndShapes(){
    std::vector<std::uint32_t> pixels(64*64,0);
    Bitmap bitmap(64,64,64*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(pixels.data()));
    Graphics g(&bitmap);
    g.Clear(Color(255,0,0,0));
    g.SetSmoothingMode(SmoothingModeNone);
    SolidBrush white(Color(255,255,255,255));
    g.TranslateTransform(10,10);
    g.ScaleTransform(2,2);
    g.FillRectangle(&white,RectF(0,0,5,5));
    // 10..20 in device pixels.
    CHECK(closeColor(argbAt(pixels,64,12,12),255,255,255));
    CHECK(!closeColor(argbAt(pixels,64,22,22),255,255,255));
    g.ResetTransform();

    Pen pen(Color(255,0,255,0),1.0f);
    g.DrawRectangle(&pen,RectF(40,40,10,10));
    CHECK(closeColor(argbAt(pixels,64,40,40),0,255,0,255,12));
    CHECK(!closeColor(argbAt(pixels,64,45,45),0,255,0));

    GraphicsPath path;
    path.AddEllipse(RectF(30,2,16,16));
    SolidBrush blue(Color(255,0,0,255));
    g.FillPath(&blue,&path);
    CHECK(closeColor(argbAt(pixels,64,38,10),0,0,255));
    CHECK(closeColor(argbAt(pixels,64,30,2),0,0,0));

    // Matrix GetElements round-trips and maps points.
    Matrix m;
    m.Translate(5,7);
    m.Scale(2,3,MatrixOrderAppend);
    PointF pts[1]={{1,1}};
    m.TransformPoints(pts,1);
    CHECK(std::abs(pts[0].X-12.f)<.01f && std::abs(pts[0].Y-24.f)<.01f);
    return true;
}

bool testClipAndGradient(){
    std::vector<std::uint32_t> pixels(40*20,0);
    Bitmap bitmap(40,20,40*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(pixels.data()));
    Graphics g(&bitmap);
    g.Clear(Color(255,0,0,0));
    g.SetClip(RectF(10,0,10,20));
    SolidBrush white(Color(255,255,255,255));
    g.FillRectangle(&white,RectF(0,0,40,20));
    CHECK(closeColor(argbAt(pixels,40,15,10),255,255,255));
    CHECK(closeColor(argbAt(pixels,40,5,10),0,0,0));
    CHECK(closeColor(argbAt(pixels,40,25,10),0,0,0));
    g.ResetClip();

    LinearGradientBrush gradient(PointF(0,0),PointF(0,20),
        Color(255,255,0,0),Color(255,0,0,255));
    CHECK(gradient.qtBrush().gradient()!=nullptr);
    g.FillRectangle(&gradient,RectF(0,0,40,20));
    // Top row near red, bottom row near blue, middle has both channels.
    CHECK(closeColor(argbAt(pixels,40,2,0),255,0,0,255,24));
    CHECK(closeColor(argbAt(pixels,40,2,19),0,0,255,255,24));
    const auto mid=argbAt(pixels,40,2,10);
    CHECK(mid!=0 && int((mid>>16)&0xff)>40 && int(mid&0xff)>40);
    return true;
}

bool testTextLayoutAndPath(){
    std::vector<std::uint32_t> pixels(200*60,0);
    Bitmap bitmap(200,60,200*4,PixelFormat32bppPARGB,reinterpret_cast<BYTE*>(pixels.data()));
    Graphics g(&bitmap);
    g.Clear(Color(255,0,0,0));
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);

    Font font(L"DejaVu Sans",16.0f,FontStyleBold);
    CHECK(font.GetLastStatus()==Ok);
    SolidBrush white(Color(255,255,255,255));
    StringFormat format;
    format.SetAlignment(StringAlignmentFar);
    format.SetLineAlignment(StringAlignmentNear);
    RectF measured{};
    CHECK(g.MeasureString(L"HELLO",-1,&font,RectF(0,0,100,40),&format,&measured)==Ok);
    CHECK(measured.Width>10 && measured.Height>8);
    g.DrawString(L"HELLO",-1,&font,RectF(20,4,120,30),&format,&white);
    int lit=0;
    for(auto p:pixels)if(p)++lit;
    CHECK(lit>5);

    // Second pass overwrites cleanly.
    std::fill(pixels.begin(),pixels.end(),0);
    g.Clear(Color(255,0,0,0));
    g.DrawString(L"OK",-1,&font,PointF(10,30),nullptr,&white);
    lit=0;
    for(auto p:pixels)if(p)++lit;
    CHECK(lit>2);

    GraphicsPath textPath;
    FontFamily family(L"DejaVu Sans");
    CHECK(textPath.AddString(L"Q",-1,&family,FontStyleBold,24,PointF(0,40),nullptr)==Ok);
    RectF bounds{};
    CHECK(textPath.GetBounds(&bounds)==Ok);
    CHECK(bounds.Width>0 && bounds.Height>0);
    return true;
}

bool testEmptyAndInvalidHandles(){
    Bitmap invalid(-5,10);
    CHECK(invalid.GetLastStatus()!=Ok || invalid.GetWidth()==0);
    // Wrapping nullptr bytes must fail rather than crash.
    Bitmap nullWrap(4,4,16,PixelFormat32bppPARGB,static_cast<BYTE*>(nullptr));
    CHECK(nullWrap.GetLastStatus()!=Ok);
    Graphics g(&nullWrap);
    CHECK(g.GetLastStatus()!=Ok);
    g.Clear(Color::White);
    SolidBrush b(Color::White);
    g.FillRectangle(&b,RectF(0,0,1,1));
    RectF clip{};
    CHECK(g.GetVisibleClipBounds(&clip)!=Ok);
    return true;
}

} // namespace

int main(){
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    int argc=0;
    char** argv=nullptr;
    QApplication app(argc,argv);

    struct Case {const char* name; bool (*run)();};
    const Case cases[]={
        {"owned_bitmap_fill_and_alpha",testOwnedBitmapFillAndAlpha},
        {"external_storage_write_through",testExternalStorageWriteThrough},
        {"transforms_and_shapes",testTransformsAndShapes},
        {"clip_and_gradient",testClipAndGradient},
        {"text_layout_and_path",testTextLayoutAndPath},
        {"empty_and_invalid_handles",testEmptyAndInvalidHandles},
    };
    int passed=0;
    for(const auto& item:cases){
        const bool ok=item.run();
        std::cout<<(ok?"[PASS] ":"[FAIL] ")<<item.name<<std::endl;
        if(!ok)return 1;
        ++passed;
    }
    std::cout<<passed<<"/"<<int(std::size(cases))<<" Gdiplus shim tests passed."<<std::endl;
    return 0;
}
