#include <thread>
#include <shlobj.h>
#pragma comment(lib, "shell32.lib")
#include "WindowsLookOverlay.hpp"
// Desktop-only ML research worker. No Windows authentication or credential access.
#include <windows.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <openvino/openvino.hpp>
#include <opencv2/opencv.hpp>
#include <opencv2/objdetect/face.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <numeric>
#include <random>
#include <stdexcept>
#include <vector>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <sstream>
#include <iomanip>
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
using Vec=std::vector<float>;
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
fs::path profile(){
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)) && p) {
        fs::path res = fs::path(p) / L"WindowsLook" / L"mobilefacenet-v2.dpapi";
        CoTaskMemFree(p);
        return res;
    }
    const wchar_t* env = _wgetenv(L"LOCALAPPDATA");
    if (env) return fs::path(env) / L"WindowsLook" / L"mobilefacenet-v2.dpapi";
    return fs::path(L"C:\\ProgramData\\WindowsLook\\mobilefacenet-v2.dpapi");
}
std::vector<unsigned char> read(const fs::path& p){std::ifstream f(p,std::ios::binary); require(bool(f),"File missing or unreadable"); return {std::istreambuf_iterator<char>(f),{}};}
// Bind templates to exact model bytes, not merely the output dimension.
std::array<unsigned char,32> digest(const fs::path& p){auto b=read(p);std::array<unsigned char,32> d{};BCRYPT_ALG_HANDLE h=nullptr;require(BCryptOpenAlgorithmProvider(&h,BCRYPT_SHA256_ALGORITHM,nullptr,0)==0,"SHA256 unavailable");auto st=BCryptHash(h,nullptr,0,b.data(),static_cast<ULONG>(b.size()),d.data(),static_cast<ULONG>(d.size())); BCryptCloseAlgorithmProvider(h,0);require(st==0,"SHA256 failed");return d;}
Vec normalized(Vec v){double n=0;for(float x:v){require(std::isfinite(x),"Nonfinite embedding");n+=double(x)*x;}require(n>1e-12,"Zero embedding");for(auto& x:v)x=float(x/std::sqrt(n));return v;}
float dot(const Vec&a,const Vec&b){require(a.size()==b.size(),"Embedding size mismatch");return std::inner_product(a.begin(),a.end(),b.begin(),0.f);}
void save(const std::vector<Vec>& v,const std::array<unsigned char,32>& hash){require(v.size()==9,"Expected nine embeddings");std::vector<unsigned char> raw(hash.begin(),hash.end());for(auto& x:v){require(x.size()==512,"Wrong embedding length");auto p=reinterpret_cast<const unsigned char*>(x.data());raw.insert(raw.end(),p,p+512*sizeof(float));}DATA_BLOB in{DWORD(raw.size()),raw.data()},out{};require(CryptProtectData(&in,L"WindowsLook ML v2 research profile",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out),"DPAPI encryption failed");auto p=profile();fs::create_directories(p.parent_path());auto tmp=p;tmp+=L".tmp";{std::ofstream f(tmp,std::ios::binary|std::ios::trunc);f.write(reinterpret_cast<char*>(out.pbData),out.cbData);LocalFree(out.pbData);require(bool(f),"Profile write failed");}require(MoveFileExW(tmp.c_str(),p.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH),"Profile replace failed");}
std::vector<Vec> load(const std::array<unsigned char,32>& hash){auto b=read(profile());require(b.size()<100000,"Profile too large");DATA_BLOB in{DWORD(b.size()),b.data()},out{};require(CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out),"DPAPI decrypt failed");std::vector<unsigned char> raw(out.pbData,out.pbData+out.cbData);LocalFree(out.pbData);require(raw.size()==32+9*512*sizeof(float)&&std::equal(hash.begin(),hash.end(),raw.begin()),"Profile/model mismatch; re-enroll");std::vector<Vec> v;for(int i=0;i<9;i++){Vec x(512);std::memcpy(x.data(),raw.data()+32+i*512*sizeof(float),512*sizeof(float));v.push_back(normalized(std::move(x)));}return v;}
struct Runner{
 ov::CompiledModel compiled; ov::InferRequest request; ov::Shape shape; size_t count; ov::Tensor input;
 Runner(ov::Core& core,const std::shared_ptr<ov::Model>& model,const std::string& device,size_t side,size_t outputs):shape{1,3,side,side},count(outputs){require(model->inputs().size()==1&&model->outputs().size()==1,"Unexpected model ports");require(model->input().get_shape()==shape&&model->input().get_element_type()==ov::element::f32,"Unexpected input contract");compiled=core.compile_model(model,device,ov::hint::performance_mode(ov::hint::PerformanceMode::LATENCY));request=compiled.create_infer_request();input=ov::Tensor(ov::element::f32,shape);request.set_input_tensor(input);require(ov::shape_size(compiled.output().get_shape())==count&&compiled.output().get_element_type()==ov::element::f32,"Unexpected output contract");}
 Vec run(const Vec& in){require(in.size()==ov::shape_size(shape),"Invalid input length");std::copy(in.begin(),in.end(),input.data<float>());request.infer();auto out=request.get_output_tensor();Vec v(out.data<float>(),out.data<float>()+count);for(auto x:v)require(std::isfinite(x),"Nonfinite inference result");return v;}
};
Vec pixels(const cv::Mat& bgr,int side,const std::array<float,3>& mean,const std::array<float,3>& scale){cv::Mat rgb;cv::resize(bgr,rgb,{side,side});cv::cvtColor(rgb,rgb,cv::COLOR_BGR2RGB);Vec result(3*side*side);for(int y=0;y<side;y++)for(int x=0;x<side;x++)for(int c=0;c<3;c++)result[c*side*side+y*side+x]=(rgb.at<cv::Vec3b>(y,x)[c]-mean[c])/scale[c];return result;}
Vec arcInput(const cv::Mat& m){return pixels(m,112,{127.5f,127.5f,127.5f},{127.5f,127.5f,127.5f});}
Vec spoofInput(const cv::Mat& m){return pixels(m,128,{151.2405f,119.5950f,107.8395f},{63.0105f,56.4570f,55.0035f});}
// Least-squares similarity transform from YuNet's five landmarks to ArcFace's 112px reference.
cv::Mat align(const cv::Mat& frame,const float* f){const std::array<cv::Point2d,5> dst{{{38.2946,51.6963},{73.5318,51.5014},{56.0252,71.7366},{41.5493,92.3655},{70.7299,92.2041}}};cv::Point2d a{},b{};for(int i=0;i<5;i++){a+=cv::Point2d(f[4+2*i],f[5+2*i]);b+=dst[i];}a*=.2;b*=.2;double den=0,u=0,v=0;for(int i=0;i<5;i++){auto p=cv::Point2d(f[4+2*i],f[5+2*i])-a;auto q=dst[i]-b;den+=p.dot(p);u+=p.x*q.x+p.y*q.y;v+=p.x*q.y-p.y*q.x;}require(den>1e-6,"Invalid landmarks");u/=den;v/=den;cv::Mat m=(cv::Mat_<double>(2,3)<<u,-v,b.x-u*a.x+v*a.y,v,u,b.y-v*a.x-u*a.y);cv::Mat out;cv::warpAffine(frame,out,m,{112,112});return out;}
void benchmark(ov::Core& core,const std::shared_ptr<ov::Model>& model,size_t side,size_t outputs){std::mt19937 rng(42);std::uniform_real_distribution<float>d(-1,1);std::vector<Vec> inputs(8,Vec(3*side*side));for(auto& a:inputs)for(auto& x:a)x=d(rng);Runner ref(core,model,"CPU",side,outputs);std::vector<Vec> baseline;for(auto&a:inputs)baseline.push_back(ref.run(a));for(const auto& device:std::vector<std::string>{"CPU","NPU"}){for(bool half:{false,true}){try{auto m=model->clone();if(half){auto target=profile().parent_path()/"cache"/("compressed-"+std::to_string(side)+".xml");ov::save_model(m,target.string(),true);m=core.read_model(target.string());}
 auto t=Clock::now();Runner r(core,m,device,side,outputs);double compile=std::chrono::duration<double,std::milli>(Clock::now()-t).count();for(int i=0;i<4;i++)r.run(inputs[i]);std::vector<double> times;float minCos=1,maxAbs=0;for(int i=0;i<40;i++){auto start=Clock::now();auto x=r.run(inputs[i%8]);times.push_back(std::chrono::duration<double,std::milli>(Clock::now()-start).count());minCos=std::min(minCos,dot(normalized(x),normalized(baseline[i%8])));for(size_t j=0;j<x.size();j++)maxAbs=std::max(maxAbs,std::abs(x[j]-baseline[i%8][j]));}std::sort(times.begin(),times.end());std::cout<<device<<' '<<(half?"FP16-weights":"FP32-source")<<" compile_ms="<<compile<<" median_ms="<<times[20]<<" p95_ms="<<times[37]<<" min_cos="<<minCos<<" max_abs="<<maxAbs<<'\n';}catch(const std::exception&e){std::cout<<device<<' '<<(half?"FP16-weights":"FP32-source")<<" unavailable: "<<e.what()<<'\n';}}}}

// NPU first, original weights; a device failure is not a biometric result.
struct LiveRunner {
    ov::Core& core; std::shared_ptr<ov::Model> model;
    std::string name, device; size_t side, outputs;
    std::unique_ptr<Runner> runner; double sumMs=0; size_t calls=0;
    void start(const std::string& target) {
        auto begin=Clock::now();
        auto candidate=std::make_unique<Runner>(core,model,target,side,outputs);
        // Validate one synthetic request before opening the camera.
        candidate->run(Vec(3*side*side,0.f));
        runner=std::move(candidate); device=target;
        std::cout<<name<<" device="<<device<<" initialization_ms="
                 <<std::chrono::duration<double,std::milli>(Clock::now()-begin).count()<<std::endl;
    }
    LiveRunner(ov::Core& c,std::shared_ptr<ov::Model> m,std::string n,size_t sz,size_t out,bool cpuOnly)
        :core(c),model(std::move(m)),name(std::move(n)),side(sz),outputs(out) {
        if(!cpuOnly) { try {start("NPU");return;} catch(const std::exception& e) {
            std::cout<<name<<" NPU initialization failed; using CPU: "<<e.what()<<std::endl;
        }}
        start("CPU");
    }
    Vec run(const Vec& input) {
        auto t=Clock::now(); Vec v;
        try {v=runner->run(input);} catch(const std::exception& e) {
            if(device!="NPU") throw;
            std::cout<<name<<" NPU inference failed; switching to CPU: "<<e.what()<<std::endl;
            start("CPU"); t=Clock::now(); v=runner->run(input);
        }
        sumMs+=std::chrono::duration<double,std::milli>(Clock::now()-t).count();++calls;return v;
    }
    void report() const {std::cout<<name<<" final_device="<<device<<" calls="<<calls
        <<" mean_infer_ms="<<(calls?sumMs/calls:0)<<std::endl;}
};
struct Pose {const char* label; int x,y;};
// Screen-relative directions after mirroring; guide only, not a liveness test.
const std::array<Pose,9> poses{{{"Look straight ahead",0,0},{"Turn gently upward",0,-1},
    {"Turn toward the upper right",1,-1},{"Turn gently right",1,0},{"Turn toward the lower right",1,1},
    {"Turn gently downward",0,1},{"Turn toward the lower left",-1,1},{"Turn gently left",-1,0},{"Turn toward the upper left",-1,-1}}};
cv::Point2f poseProxy(const float* f) {
    cv::Point2f eyes=(cv::Point2f(f[4],f[5])+cv::Point2f(f[6],f[7]))*.5f;
    cv::Point2f mouth=(cv::Point2f(f[10],f[11])+cv::Point2f(f[12],f[13]))*.5f;
    auto distance=float(cv::norm(cv::Point2f(f[4]-f[6],f[5]-f[7])));
    auto height=mouth.y-eyes.y;
    require(distance>1&&height>1,"Invalid pose landmarks");
    return {-(f[8]-eyes.x)/distance,(f[9]-eyes.y)/height};
}
struct Guide {
    size_t count=0; cv::Point2f neutral{},smooth{},last{}; bool hasSmooth=false,holding=false,tooFar=false;
    std::string farHint="";
    Clock::time_point since{}; float progress=0;
    void reset(){holding=false;tooFar=false;farHint="";progress=0;}
    void softDecay(){holding=false;progress=std::max(0.f,progress-0.025f);}
    bool update(bool valid,cv::Point2f rawP) {
        if(!valid){hasSmooth=false;tooFar=false;softDecay();return false;}
        // Exponential moving average (EMA) smoothing like Glance for jitter-free ring tracking
        if(!hasSmooth){smooth=rawP;hasSmooth=true;}
        else{smooth=smooth*0.65f+rawP*0.35f;}
        cv::Point2f p=smooth;

        auto target=poses[count]; auto d=p-neutral;
        tooFar=false; farHint="";
        if(count>0){
            if(target.x!=0 && target.x*d.x > 0.22f){tooFar=true;farHint=target.x>0?"Too far right — ease back slightly":"Too far left — ease back slightly";}
            else if(target.y!=0 && target.y*d.y > 0.17f){tooFar=true;farHint=target.y>0?"Chin too low — lift slightly":"Chin too high — lower slightly";}
        }
        if(tooFar){softDecay();return false;}

        auto axis=[](int dir,float value,float threshold){return dir==0?std::abs(value)<threshold*2.2f:dir*value>=threshold;};
        bool aimed=count==0?(std::abs(p.x)<.24f && std::abs(p.y-0.55f)<.35f):(axis(target.x,d.x,.065f)&&axis(target.y,d.y,.050f));
        if(!aimed){softDecay();return false;}

        auto now=Clock::now();
        if(!holding){
            since=now-std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(progress*0.42));
            holding=true;
        } else if(cv::norm(p-last)>.075){
            since=now-std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(progress*0.32));
        }
        last=p;
        progress=std::min(1.f,float(std::chrono::duration<double>(now-since).count()/0.42));
        if(progress<1)return false;
        if(count==0)neutral=p;
        ++count;reset();return true;
    }
};
void centerText(cv::Mat& canvas,const std::string& text,int y,double scale,cv::Scalar color,int thickness=1){
    int baseline=0;auto size=cv::getTextSize(text,cv::FONT_HERSHEY_SIMPLEX,scale,thickness,&baseline);
    cv::putText(canvas,text,{(canvas.cols-size.width)/2,y},cv::FONT_HERSHEY_SIMPLEX,scale,color,thickness,cv::LINE_AA);
}
std::string fmt(float value){if(value<0)return "--";std::ostringstream s;s<<std::fixed<<std::setprecision(3)<<value;return s.str();}
// Directions are relative to the mirrored preview. These are landmark offsets,
// not calibrated head angles or evidence of liveness.
std::string poseInstruction(const Pose& p) {
    if(p.x==0 && p.y==0) return "Look straight ahead";
    std::string s=p.x<0?"Turn left":p.x>0?"Turn right":"";
    if(p.y!=0) {if(!s.empty())s+=" + ";s+=p.y<0?"lift chin":"lower chin";}
    return s;
}
std::string axisHint(int dir,float value,float limit,const char* negative,const char* positive) {
    if(dir==0) {if(std::abs(value)<limit*1.7f)return "";return value>0?negative:positive;}
    if(dir*value>=limit)return "";
    return dir<0?negative:positive;
}
std::string correction(const Guide& guide,cv::Point2f pose) {
    if(guide.count==0) {
        if(std::abs(pose.x)<.22f)return "Hold still";
        return pose.x>0?"Turn slightly left":"Turn slightly right";
    }
    const auto target=poses[guide.count]; auto delta=pose-guide.neutral;
    auto x=axisHint(target.x,delta.x,.072f,"Turn slightly left","Turn slightly right");
    auto y=axisHint(target.y,delta.y,.056f,"Tilt chin slightly up","Tilt chin slightly down");
    if(x.empty()&&y.empty())return "Hold still - capture in progress";
    if(x.empty())return y;
    if(y.empty())return x;
    return x+" / "+y;
}
void drawCheckmarkBadge(cv::Mat& canvas, cv::Point center, int radius) {
    cv::circle(canvas, center, radius, cv::Scalar(89, 199, 52), -1, cv::LINE_AA);
    std::vector<cv::Point> pts = {
        {center.x - int(radius * 0.42), center.y + int(radius * 0.04)},
        {center.x - int(radius * 0.12), center.y + int(radius * 0.34)},
        {center.x + int(radius * 0.46), center.y - int(radius * 0.30)}
    };
    cv::polylines(canvas, pts, false, cv::Scalar(255, 255, 255), 5, cv::LINE_AA);
}

void drawFaceIdRing(cv::Mat& canvas, cv::Point center, const Guide& guide, bool valid, cv::Point2f pose, bool complete) {
    constexpr int kTotalTicks = 60;
    const int innerR = 166;
    const int outerR = 190;
    const cv::Scalar tickDim(56, 56, 62);
    const cv::Scalar tickTarget(255, 196, 110);  // Subtle Apple blue-white target arc (BGR)
    const cv::Scalar tickActive(89, 199, 52);    // Apple Face ID Green (BGR)
    const cv::Scalar tickLeading(155, 245, 120);
    const cv::Scalar tickWarn(70, 165, 255);

    const double ticksPerSector = double(kTotalTicks) / 8.0;

    // Smoothly interpolate tick progress frame-to-frame for fluid Apple-like motion
    static double smoothTicks = 0.0;
    if (!complete && guide.count == 0 && guide.progress < 0.05f) smoothTicks = 0.0;

    double targetTicks = 0.0;
    if (complete) {
        targetTicks = double(kTotalTicks);
    } else if (guide.count >= 1) {
        targetTicks = (double(guide.count - 1) + double(guide.progress)) * ticksPerSector;
    }
    smoothTicks += (targetTicks - smoothTicks) * 0.32;
    if (complete) smoothTicks = double(kTotalTicks);

    int targetStart = (guide.count >= 1 && !complete) ? int(std::floor((guide.count - 1) * ticksPerSector)) : -1;
    int targetEnd   = (guide.count >= 1 && !complete) ? int(std::ceil(guide.count * ticksPerSector)) : -1;

    for (int i = 0; i < kTotalTicks; ++i) {
        double theta = -CV_PI * 0.5 + (2.0 * CV_PI * i) / kTotalTicks;
        double cosT = std::cos(theta);
        double sinT = std::sin(theta);

        bool isFilled = (double(i) + 0.35 <= smoothTicks);
        bool isLeading = (!complete && guide.count >= 1 && guide.holding && std::abs(double(i) - smoothTicks) < 1.3);
        bool isTargetSector = (!isFilled && i >= targetStart && i < targetEnd);

        // Smooth wave bulge near the active leading edge
        double distToLead = std::abs(double(i) - smoothTicks);
        int waveBoost = (!complete && guide.holding && distToLead < 3.0) ? int(std::round((3.0 - distToLead) * 2.5)) : 0;

        int rStart = innerR;
        int rEnd = outerR + waveBoost + (isFilled ? 4 : (isTargetSector ? 2 : 0));
        cv::Point p1(center.x + cvRound(cosT * rStart), center.y + cvRound(sinT * rStart));
        cv::Point p2(center.x + cvRound(cosT * rEnd),   center.y + cvRound(sinT * rEnd));

        cv::Scalar col = isLeading ? tickLeading
            : (isFilled ? tickActive
            : (isTargetSector ? (guide.tooFar ? tickWarn : tickTarget) : tickDim));
        int thickness = (isFilled || isLeading) ? 3 : 2;
        cv::line(canvas, p1, p2, col, thickness, cv::LINE_AA);
    }

    // Subtle Apple-style orbital head-tracking pill on the outer ring
    if (!complete && guide.count >= 1 && valid && guide.hasSmooth) {
        cv::Point2f d = guide.smooth - guide.neutral;
        if (std::hypot(d.x, d.y) > 0.018f) {
            double headTheta = std::atan2(d.y, d.x);
            cv::Point dotPos(center.x + cvRound(std::cos(headTheta) * (outerR + 15)),
                             center.y + cvRound(std::sin(headTheta) * (outerR + 15)));
            cv::Scalar dotCol = guide.holding ? tickActive : (guide.tooFar ? tickWarn : tickTarget);
            cv::circle(canvas, dotPos, 6, cv::Scalar(18, 18, 20), -1, cv::LINE_AA);
            cv::circle(canvas, dotPos, 4, dotCol, -1, cv::LINE_AA);
        }
    }

    // Initial center framing brackets with smooth green sweep
    if (!complete && guide.count == 0) {
        const cv::Scalar frameCol = guide.holding ? tickActive : (valid ? cv::Scalar(235, 235, 240) : cv::Scalar(90, 90, 98));
        int bR = 114;
        int span = 26;
        for (int q = 0; q < 4; ++q) {
            double startDeg = 32.0 + q * 90.0;
            cv::ellipse(canvas, center, {bR, bR}, 0, startDeg, startDeg + span, frameCol, 3, cv::LINE_AA);
        }
        if (guide.holding && guide.progress > 0.01f) {
            cv::ellipse(canvas, center, {innerR + 7, innerR + 7}, 0, -90.0, -90.0 + 360.0 * guide.progress, tickActive, 3, cv::LINE_AA);
        }
    }
}

cv::Mat render(const cv::Mat& frame,bool enrollment,const Guide& guide,bool valid,float score,float real,const std::string& device,const std::string& spoofDevice,cv::Point2f pose,bool complete=false) {
    cv::Mat canvas(685,640,CV_8UC3,cv::Scalar(16,16,18));
    const cv::Scalar white(248,248,250),muted(148,148,156),blue(255,196,110),green(89,199,52),warn(70,165,255),dim(56,56,62);

    // Header
    centerText(canvas,"W I N D O W S L O O K",38,.50,muted,1);
    centerText(canvas,complete?"Face ID Is Now Set Up":enrollment?"Set Up Face ID":"Face Diagnostic",80,.92,white,2);

    // Circular webcam preview with subtle vignette border
    const cv::Point center(320,295);const int radius=152;const int side=2*radius;
    cv::Mat mirror;cv::flip(frame,mirror,1);
    int sz=std::min(mirror.cols,mirror.rows);cv::Rect crop((mirror.cols-sz)/2,(mirror.rows-sz)/2,sz,sz);
    cv::Mat preview;cv::resize(mirror(crop),preview,{side,side});
    cv::Mat mask(side,side,CV_8UC1,cv::Scalar(0));cv::circle(mask,{radius,radius},radius-1,cv::Scalar(255),-1,cv::LINE_AA);
    preview.copyTo(canvas(cv::Rect(center.x-radius,center.y-radius,side,side)),mask);

    // Subtle dark bezel ring around camera circle
    cv::circle(canvas,center,radius,cv::Scalar(36,36,40),2,cv::LINE_AA);

    if(enrollment){
        drawFaceIdRing(canvas, center, guide, valid, pose, complete);
        if(complete) {
            drawCheckmarkBadge(canvas, {center.x, center.y + radius - 18}, 24);
            centerText(canvas,"First Face ID scan complete",538,.74,green,2);
            centerText(canvas,"Your encrypted biometric profile is ready.",572,.52,muted,1);
        } else if (guide.count == 0) {
            centerText(canvas,"Position your face within the frame",536,.70,white,2);
            centerText(canvas,valid?(guide.holding?"Hold still to calibrate center":"Center your face inside the brackets"):"Move into the camera view",570,.54,guide.holding?green:muted,1);
        } else {
            centerText(canvas,poseInstruction(poses[guide.count]),536,.74,white,2);
            std::string subHint = !valid ? "Keep your face inside the circle"
                : (guide.tooFar ? guide.farHint
                : (guide.holding ? "Hold steady — capturing angle..." : correction(guide,guide.hasSmooth?guide.smooth:pose)));
            cv::Scalar hintCol = guide.holding ? green : (guide.tooFar ? warn : blue);
            centerText(canvas,subHint,570,.54,hintCol,1);
        }
    } else {
        // Apple Face ID 60-tick diagnostic ring that fills based on live recognition similarity & match state
        constexpr int kTotalTicks = 60;
        const int innerR = 166;
        const int outerR = 190;
        static double diagSmooth = 0.0;
        double targetDiag = 0.0;
        bool matched = (valid && score >= 0.44f && real >= 0.002f);
        if (valid && score > 0.0f) {
            targetDiag = std::clamp(double(score / 0.44f), 0.15, 1.0) * kTotalTicks;
        }
        diagSmooth += (targetDiag - diagSmooth) * 0.28;
        if (!valid) diagSmooth *= 0.85;

        for (int i = 0; i < kTotalTicks; ++i) {
            double theta = -CV_PI * 0.5 + (2.0 * CV_PI * i) / kTotalTicks;
            double cosT = std::cos(theta);
            double sinT = std::sin(theta);
            bool isFilled = (double(i) + 0.35 <= diagSmooth);
            double distLead = std::abs(double(i) - diagSmooth);
            int waveBoost = (valid && distLead < 3.0) ? int(std::round((3.0 - distLead) * 2.2)) : 0;

            cv::Point p1(center.x + cvRound(cosT * innerR), center.y + cvRound(sinT * innerR));
            cv::Point p2(center.x + cvRound(cosT * (outerR + waveBoost + (isFilled ? 4 : 0))),
                         center.y + cvRound(sinT * (outerR + waveBoost + (isFilled ? 4 : 0))));
            cv::Scalar col = isFilled ? (matched ? green : blue) : dim;
            cv::line(canvas, p1, p2, col, isFilled ? 3 : 2, cv::LINE_AA);
        }
        if (matched) {
            drawCheckmarkBadge(canvas, {center.x, center.y + radius - 18}, 24);
        }
        centerText(canvas,matched?"Face Verified":(valid?"Scanning Face...":"Center your face in the circle"),536,.72,matched?green:white,2);
        centerText(canvas,"Similarity "+fmt(score)+"   |   Liveness "+fmt(real),570,.55,muted);
    }

    // Footer
    centerText(canvas,"Recognition: "+device+"  |  Liveness: "+spoofDevice,634,.45,muted);
    centerText(canvas,"Desktop research only  |  Esc to cancel",660,.44,muted);
    return canvas;
}
static void VLog(const std::string& msg) {
    static auto t0 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::ofstream lf("C:\\ProgramData\\WindowsLook\\verify.log", std::ios::app);
    lf << "[" << (long long)ms << "ms] " << msg << "\n";
    lf.flush();
}
int main(int argc,char**argv){
    cv::setNumThreads(1);
    _putenv("OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS=0");
    std::cout<<std::unitbuf;try{
    WindowsLookOverlay overlay;
    require(argc>=2,"Use benchmark, enroll or match");std::string mode = *std::next(argv, 1);int camera=0;bool cpuOnly=false;
    for(int i=2;i<argc;i++){std::string opt=argv[i];if(opt=="--camera"&&i+1<argc)camera=std::stoi(*std::next(argv, ++i));
        else if(opt=="--cpu")cpuOnly=true;else throw std::runtime_error("Unknown option");}
    auto startup=Clock::now();auto root=fs::current_path();auto models=root/"models";auto arc=models/"w600k_mbf.onnx";
    require(mode=="benchmark"||mode=="enroll"||mode=="match"||mode=="--verify-once","Unknown mode");
    bool verifyOnce = (mode=="--verify-once");
    bool enrollment = (mode=="enroll");

    // Start Face ID overlay immediately on --verify-once so UI appears with zero delay
    if (verifyOnce) overlay.Start();

    if (mode == "benchmark") {
        ov::Core core;auto cache=profile().parent_path()/"cache";fs::create_directories(cache);core.set_property(ov::cache_dir(cache.string()));
        auto am=core.read_model(arc.string());auto sm=core.read_model((models/"anti-spoof-mn3.onnx").string());
        if(am->input().get_partial_shape().is_dynamic())am->reshape(ov::PartialShape{1,3,112,112});
        if(sm->input().get_partial_shape().is_dynamic())sm->reshape(ov::PartialShape{1,3,128,128});
        std::cout<<"Model load and reshape_ms="<<std::chrono::duration<double,std::milli>(Clock::now()-startup).count()<<std::endl;
        std::cout<<"ArcFace synthetic input benchmark\n";benchmark(core,am,112,512);std::cout<<"Anti-spoof synthetic input benchmark\n";benchmark(core,sm,128,2);return 0;
    }

    // Load & compile OpenVINO models + YuNet on a background thread while camera opens on main COM thread
    ov::Core core;
    std::unique_ptr<LiveRunner> recPtr, spoofPtr;
    cv::Ptr<cv::FaceDetectorYN> detector;
    std::array<unsigned char, 32> hash{};
    std::vector<Vec> known;
    std::exception_ptr mlErr = nullptr;

    std::thread mlThread([&]() {
        try {
            auto cache=profile().parent_path()/"cache";fs::create_directories(cache);core.set_property(ov::cache_dir(cache.string()));
            auto am=core.read_model(arc.string());auto sm=core.read_model((models/"anti-spoof-mn3.onnx").string());
            if(am->input().get_partial_shape().is_dynamic())am->reshape(ov::PartialShape{1,3,112,112});
            if(sm->input().get_partial_shape().is_dynamic())sm->reshape(ov::PartialShape{1,3,128,128});
            recPtr = std::make_unique<LiveRunner>(core,am,"MobileFaceNet",112,512,cpuOnly);
            spoofPtr = std::make_unique<LiveRunner>(core,sm,"Anti-spoof",128,2,cpuOnly);
            hash=digest(arc);
            if(!enrollment) known=load(hash);
            detector=cv::FaceDetectorYN::create((models/"face_detection_yunet_2023mar.onnx").string(),"",{640,480},.75f,.3f,100);
        } catch (...) {
            mlErr = std::current_exception();
        }
    });

    cv::VideoCapture cap;
    cv::Mat prewarmedFrame;
    double camInitMs = 0.0;
    {
        auto cStart = Clock::now();
        cap.open(camera, cv::CAP_MSMF);
        if (!cap.isOpened()) cap.open(camera, cv::CAP_DSHOW);
        if (cap.isOpened()) {
            cap.set(cv::CAP_PROP_FRAME_WIDTH, 640);
            cap.set(cv::CAP_PROP_FRAME_HEIGHT, 480);
            cap.set(cv::CAP_PROP_FPS, 30);
            cap.set(cv::CAP_PROP_BUFFERSIZE, 1);
            for (int w = 0; w < 4; ++w) {
                cv::Mat tmp;
                if (cap.read(tmp) && !tmp.empty()) {
                    prewarmedFrame = tmp.clone();
                    cv::Mat g;
                    cv::cvtColor(prewarmedFrame, g, cv::COLOR_BGR2GRAY);
                    if (*cv::mean(g).val >= 4.0) break;
                }
                Sleep(10);
            }
            camInitMs = std::chrono::duration<double, std::milli>(Clock::now() - cStart).count();
        }
    }

    if (mlThread.joinable()) mlThread.join();
    if (mlErr) std::rethrow_exception(mlErr);
    LiveRunner& rec = *recPtr;
    LiveRunner& spoof = *spoofPtr;
    std::vector<Vec> captured;Guide guide;
    require(cap.isOpened(),"Camera unavailable");

    const std::string window="WindowsLook | Face profile";
    if (verifyOnce) {
        std::ofstream lf("C:\\ProgramData\\WindowsLook\\verify.log", std::ios::trunc);
        lf << "verify-once started cam_init_ms=" << camInitMs << "\n"; { HANDLE hInit = CreateFileW(L"C:\\ProgramData\\WindowsLook\\status\\hint.txt", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr); if (hInit != INVALID_HANDLE_VALUE) { DWORD w = 0; const char* initTxt = "Looking for your face."; WriteFile(hInit, initTxt, 22, &w, nullptr); CloseHandle(hInit); } }
        } else {
        cv::namedWindow(window,cv::WINDOW_AUTOSIZE);
        if (!enrollment) overlay.Start();
    }

    auto deadline=Clock::now()+std::chrono::seconds(enrollment?180:(verifyOnce?12:15));int streak=0;float best=-1;Vec liveScores;
    bool firstFrame=true; cv::Size detectorSize(640,480);
    while(Clock::now()<deadline){
        cv::Mat frame,faces;
        if (firstFrame && !prewarmedFrame.empty()) {
            frame = std::move(prewarmedFrame);
        } else {
            require(cap.read(frame)&&!frame.empty(),"Camera read failed"); frame = frame.clone();
        }
        if(firstFrame){
            if(verifyOnce) {
                cv::Mat g0; cv::cvtColor(frame, g0, cv::COLOR_BGR2GRAY);
                cv::Scalar m0, s0; cv::meanStdDev(g0, m0, s0);
                { std::ofstream lf("C:\\ProgramData\\WindowsLook\\verify.log", std::ios::app); lf << "first_frame mean=" << *m0.val << " stddev=" << *s0.val << " size=" << frame.cols << "x" << frame.rows << "\n"; }
                if (*s0.val < 2.5) {
                    cap.release();
                    cap.open(camera, cv::CAP_DSHOW);
                    if (cap.isOpened()) {
                        cap.set(cv::CAP_PROP_FRAME_WIDTH, 640);
                        cap.set(cv::CAP_PROP_FRAME_HEIGHT, 480);
                        cv::Mat dframe;
                        for (int k = 0; k < 5; ++k) { if (cap.read(dframe) && !dframe.empty()) frame = dframe; Sleep(30); }
                        cv::Mat g1; cv::cvtColor(frame, g1, cv::COLOR_BGR2GRAY);
                        cv::Scalar m1, s1; cv::meanStdDev(g1, m1, s1);
                        std::ofstream lf("C:\\ProgramData\\WindowsLook\\verify.log", std::ios::app);
                        lf << "dshow_fallback mean=" << *m1.val << " stddev=" << *s1.val << "\n";
                    }
                }
                overlay.Start();
            }
            std::cout<<"Camera first_frame_ms="<<camInitMs<<" worker_start_to_frame_ms="<<std::chrono::duration<double,std::milli>(Clock::now()-startup).count()<<std::endl;
            firstFrame=false;
        }
        cv::Mat detectFrame;
        {
            cv::Mat gChk; cv::cvtColor(frame, gChk, cv::COLOR_BGR2GRAY);
            double curMean = *cv::mean(gChk).val;
            if (curMean > 3.0 && curMean < 55.0) {
                double gain = std::min(3.5, 75.0 / curMean);
                frame.convertTo(detectFrame, -1, gain, 8.0);
            } else {
                detectFrame = frame;
            }
        }
        if(detectFrame.size()!=detectorSize){detector->setInputSize(detectFrame.size());detectorSize=detectFrame.size();}detector->detect(detectFrame,faces);

        Vec embedding;float real=-1,score=-1;cv::Point2f pose{};bool valid=false;
        std::wstring frameHint = L"";
        if (verifyOnce) {
            if (faces.rows == 0) {
                cv::Mat gray;
                cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
                double luma = *cv::mean(gray).val;
                if (luma > 235.0) frameHint = L"Too bright - adjust lighting";
                else if (luma < 8.0) frameHint = L"Too dark - move to light";
                else frameHint = L"Can't see your face";
            } else if (faces.rows > 1) {
                frameHint = L"Multiple faces detected";
            }
        }

        if(faces.rows==1){
            const float* f = reinterpret_cast<const float*>(faces.data);
            float fx = *f;
            float fy = *std::next(f, 1);
            float fw = *std::next(f, 2);
            float fh = *std::next(f, 3);
            if(std::min(fw,fh)>=80){
                cv::Rect roi=cv::Rect(int(fx),int(fy),int(fw),int(fh))&cv::Rect(0,0,frame.cols,frame.rows);
float cx=fx+fw*.5f,cy=fy+fh*.5f;int side=std::min(frame.cols,frame.rows);
if (verifyOnce) {
float normX = -((cx - frame.cols * 0.5f) / (frame.cols * 0.35f));
float normY = ((cy - frame.rows * 0.5f) / (frame.rows * 0.35f));
overlay.SetFaceOffset(normX, normY);
}
                bool centered=std::abs(cx-frame.cols*.5f)<side*.38f&&std::abs(cy-frame.rows*.5f)<side*.38f;
                if(roi.width>=80&&roi.height>=80&&centered){
                    if (frameHint.find(L"Too ") == std::wstring::npos) frameHint = L"";
                    pose=poseProxy(f);
                    try {
                        auto s=spoof.run(spoofInput(frame(roi)));
                        float s0 = s.front();
                        float s1 = s.back();
                        if(s0>=0&&s0<=1&&s1>=0&&s1<=1&&std::abs(s0+s1-1)<.05){
                            real=s0;
                            embedding=normalized(rec.run(arcInput(align(frame,f))));
                            valid=true;
                        } else if (enrollment) {
                            real=1.0f;
                            embedding=normalized(rec.run(arcInput(align(frame,f))));
                            valid=true;
                        } else {
                            VLog("spoof_out_of_range s0=" + std::to_string(s0) + " s1=" + std::to_string(s1));
                        }
                    } catch(const std::exception& ex) {
                        VLog(std::string("frame_eval_err: ") + ex.what());
                    }
                } else if (verifyOnce && frameHint.find(L"Too ") == std::wstring::npos) {
                    frameHint = L"Center your face";
                }
            } else if (verifyOnce && frameHint.find(L"Too ") == std::wstring::npos) {
                frameHint = L"Move closer to camera";
            }
        }

        if(enrollment){
            static bool broughtToFront=false;
            if(guide.update(valid,pose)){
                captured.push_back(embedding);
                if(captured.size()<9){  }
                if(captured.size()==9){
                     
                    save(captured,hash);cv::imshow(window,render(frame,true,guide,true,score,real,rec.device,spoof.device,pose,true));cap.release();cv::waitKey(850);cv::destroyWindow(window);
                    rec.report();spoof.report();std::cout<<"Research profile saved. Pose guidance is approximate; no certified liveness or authentication.\n";return 0;
                }
            }
            cv::imshow(window,render(frame,true,guide,valid,score,real,rec.device,spoof.device,pose));
            if(!broughtToFront){
                HWND hw=FindWindowA(nullptr,window.c_str());
                if(hw){
                    SetWindowPos(hw,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW);
                    SetForegroundWindow(hw);
                    broughtToFront=true;
                }
            }
            int key=cv::waitKey(25)&255;if(key==27)return 3;
        } else if (verifyOnce) {
            static int vIter = 0; ++vIter;
            overlay.SetHint(frameHint);
            if(valid){
                for(auto& k:known)score=std::max(score,dot(k,embedding));
                best=std::max(best,score);
            }
            if(valid && score >= 0.44f && real >= 0.002f){
                streak++;
                if(streak>=2){
                    VLog("MATCH score=" + std::to_string(score) + " real=" + std::to_string(real));
                    cap.release();
                    overlay.SetState(WindowsLookAnimState::Found);
                    Sleep(350);
                    overlay.Stop();
                    VLog("EXIT_0_OK");
                    return 0;
                }
            } else if(valid) {
                streak = std::max(0, streak - 1);
            }
            Sleep(15);
                } else {
            static bool diagBroughtToFront = false;
            if(valid){
                for(auto& k:known)score=std::max(score,dot(k,embedding));
                best=std::max(best,score);
                liveScores.push_back(real);
                if(score >= 0.44f && real >= 0.002f) streak++;
                else streak = std::max(0, streak - 1);
            } else {
                streak = 0;
            }

            cv::imshow(window, render(frame, false, guide, valid, score, real, rec.device, spoof.device, pose));
            if(!diagBroughtToFront){
                HWND hw = FindWindowA(nullptr, window.c_str());
                if(hw){
                    SetWindowPos(hw, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
                    SetForegroundWindow(hw);
                    diagBroughtToFront = true;
                }
            }

            if(streak >= 8){
                overlay.SetState(WindowsLookAnimState::Found);
                cv::imshow(window, render(frame, false, guide, true, score, real, rec.device, spoof.device, pose, true));
                cap.release();
                cv::waitKey(900);
                cv::destroyWindow(window);
                overlay.Stop();
                rec.report(); spoof.report();
                auto sorted = liveScores; std::sort(sorted.begin(), sorted.end());
                std::cout << "Diagnostic complete. Best similarity=" << best << " latest liveness estimate=" << real
                    << " median liveness estimate=" << sorted[sorted.size() / 2] << " frames=" << sorted.size() << ". No authentication performed.\n";
                return 0;
            }
            int key = cv::waitKey(20) & 255;
            if(key == 27){
                cap.release();
                cv::destroyWindow(window);
                overlay.Stop();
                return 3;
            }
        }
    }
    if(verifyOnce){
        { std::ofstream lf("C:\\ProgramData\\WindowsLook\\verify.log", std::ios::app); lf << "TIMEOUT best_score=" << best << "\n"; }
        cap.release();
        overlay.SetState(WindowsLookAnimState::NotFound);
        Sleep(500);
        overlay.Stop();
        return 1;
    }
    if(!enrollment && !verifyOnce){ overlay.SetState(WindowsLookAnimState::NotFound); Sleep(500); overlay.Stop(); cv::destroyWindow(window); } std::cout<<"No completed diagnostic. Existing profile unchanged.\n";return 3;
}catch(const std::exception&e){
    std::ofstream lf("C:\\ProgramData\\WindowsLook\\verify.log", std::ios::app);
    lf << "EXCEPTION: " << e.what() << "\n";
    std::cerr<<e.what()<<'\n';return 4;
}}







































