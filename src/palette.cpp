// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "palette.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <numeric>
#include <regex>

namespace aigirl {
namespace {

using nlohmann::json;
constexpr double pi = std::numbers::pi_v<double>;
constexpr Token dark_tokens[] = {Token::Background, Token::Sidebar, Token::Surface, Token::SurfaceHover,
                                  Token::GradientStart, Token::GradientEnd};
constexpr Token accent_tokens[] = {Token::Accent, Token::AccentHover, Token::AccentSecondary};
constexpr Color white{1,1,1};
constexpr Color black{0,0,0};

struct Lab { double l{}, a{}, b{}; };
Lab operator+(Lab a, Lab b) { return {a.l+b.l, a.a+b.a, a.b+b.b}; }
Lab operator*(Lab a, double s) { return {a.l*s, a.a*s, a.b*s}; }
double distance(Lab a, Lab b) { return std::pow(a.l-b.l, 2) + std::pow(a.a-b.a, 2) + std::pow(a.b-b.b, 2); }

double clamp01(double v) { return std::clamp(v, 0., 1.); }
double wrap(double h) { return std::fmod(std::fmod(h, 360.) + 360., 360.); }
double linear(double v) { return v <= .04045 ? v / 12.92 : std::pow((v+.055)/1.055, 2.4); }
double gamma(double v) { return v <= .0031308 ? 12.92*v : 1.055*std::pow(v, 1./2.4)-.055; }
double y(Color c) { return .2126*linear(c.r) + .7152*linear(c.g) + .0722*linear(c.b); }

Lab lab(Color c) {
    const auto r=linear(c.r), g=linear(c.g), b=linear(c.b);
    const auto l=std::cbrt(.4122214708*r+.5363325363*g+.0514459929*b);
    const auto m=std::cbrt(.2119034982*r+.6806995451*g+.1073969566*b);
    const auto s=std::cbrt(.0883024619*r+.2817188376*g+.6299787005*b);
    return {.2104542553*l+.7936177850*m-.0040720468*s,
            1.9779984951*l-2.4285922050*m+.4505937099*s,
            .0259040371*l+.7827717662*m-.8086757660*s};
}
Oklch lch(Lab c) { return {c.l, std::hypot(c.a,c.b), wrap(std::atan2(c.b,c.a)*180/pi)}; }

Color rgb(Lab c) {
    const auto l=std::pow(c.l+.3963377774*c.a+.2158037573*c.b,3);
    const auto m=std::pow(c.l-.1055613458*c.a-.0638541728*c.b,3);
    const auto s=std::pow(c.l-.0894841775*c.a-1.2914855480*c.b,3);
    return {gamma(4.0767416621*l-3.3077115913*m+.2309699292*s),
            gamma(-1.2684380046*l+2.6097574011*m-.3413193965*s),
            gamma(-.0041960863*l-.7034186147*m+1.7076147010*s)};
}

Color ensure_light(Color color, Color background, double ratio) {
    if (contrast(color, background) >= ratio && y(color) > y(background))
        return color;
    double lo = 0, hi = 1;
    for (int i=0; i<17; ++i) {
        const auto middle = (lo+hi)/2;
        if (contrast(mix(color, white, middle), background) >= ratio &&
            y(mix(color, white, middle)) > y(background)) hi = middle;
        else lo = middle;
    }
    return mix(color, white, hi);
}

Palette readable(Palette palette) {
    constexpr double max_dark_luminance = .082;
    Color brightest{};
    for (const auto token : dark_tokens) {
        auto& color = palette[token];
        if (y(color) > max_dark_luminance) {
            double lo=0, hi=1;
            for (int i=0; i<16; ++i) {
                const auto f=(lo+hi)/2;
                if (y(mix(color, black, f)) > max_dark_luminance) lo=f;
                else hi=f;
            }
            color=mix(color, black, hi);
        }
        if (y(color) > y(brightest)) brightest=color;
    }
    for (const auto token : {Token::TextPrimary, Token::TextSecondary})
        palette[token] = ensure_light(palette[token], brightest, 4.65);
    for (const auto token : accent_tokens)
        palette[token] = ensure_light(palette[token], brightest, token==Token::AccentSecondary?4.65:3.15);

    auto& on_accent=palette[Token::TextOnAccent];
    const auto minimum = [&](Color text) {
        return std::min({contrast(text,palette[Token::Accent]), contrast(text,palette[Token::AccentHover]),
                         contrast(text,palette[Token::AccentSecondary])});
    };
    if (minimum(on_accent) < 4.65) on_accent=black;
    if (minimum(on_accent) < 4.65)
        for (auto token : accent_tokens) palette[token]=ensure_light(palette[token], black, 4.65);
    return palette;
}

struct Sample { Lab color; double weight{}; };
struct Cluster { Lab color; double weight{}; double score{}; };

double salience(Oklch c) {
    const double hue_delta=std::abs(std::remainder(c.h-48, 360.));
    const double skin = std::max(0., 1-hue_delta/38.) * (c.l > .57 && c.l < .92 && c.c < .18 ? 1. : 0.);
    const double chroma = std::clamp(c.c/.115, .12, 1.65);
    const double pale = c.l > .9 && c.c < .075 ? .32 : 1.;
    const double neutral = c.c < .035 ? .34 + .45*c.c/.035 : 1.;
    return (.08 + chroma*chroma) * pale * neutral * (1.-.65*skin);
}

int byte(double v) { return static_cast<int>(std::lround(255*clamp01(v))); }
std::string particle_string(ParticleStyle p) {
    switch (p) {
        case ParticleStyle::Stars: return "stars";
        case ParticleStyle::Orbit: return "orbit";
        default: return "dots";
    }
}

} // namespace

Color mix(Color a, Color b, double f) { return {std::lerp(a.r,b.r,f),std::lerp(a.g,b.g,f),std::lerp(a.b,b.b,f)}; }
Oklch to_oklch(Color c) { return lch(lab(c)); }
Color from_oklch(Oklch c) {
    c.l=clamp01(c.l);
    const auto h=c.h*pi/180., a=std::cos(h), b=std::sin(h);
    const auto convert=[&](double chroma) { return rgb({c.l, chroma*a, chroma*b}); };
    const auto valid=[](Color v) { return v.r>=-1e-6 && v.g>=-1e-6 && v.b>=-1e-6 &&
                                           v.r<=1.000001 && v.g<=1.000001 && v.b<=1.000001; };
    auto color=convert(c.c);
    if (!valid(color)) {
        double low=0,high=c.c;
        for (int i=0;i<16;++i) {
            const auto middle=(low+high)/2;
            if (valid(convert(middle))) low=middle;
            else high=middle;
        }
        color=convert(low);
    }
    return {clamp01(color.r),clamp01(color.g),clamp01(color.b)};
}

Hsl to_hsl(Color c) {
    const auto max=std::max({c.r,c.g,c.b}), min=std::min({c.r,c.g,c.b});
    const auto span=max-min, l=(max+min)/2;
    if (span < 1e-8) return {0,0,l};
    double h = max==c.r ? (c.g-c.b)/span : max==c.g ? 2+(c.b-c.r)/span : 4+(c.r-c.g)/span;
    return {wrap(60*h), span/(1-std::abs(2*l-1)), l};
}

Color from_hsl(Hsl v) {
    const auto h=wrap(v.h)/60.;
    const auto c=(1-std::abs(2*v.l-1))*v.s;
    const auto x=c*(1-std::abs(std::fmod(h,2.)-1)), m=v.l-c/2;
    constexpr int channels[6][3]={{1,2,0},{2,1,0},{0,1,2},{0,2,1},{2,0,1},{1,0,2}};
    const double values[]{m,c+m,x+m};
    const auto& order=channels[static_cast<int>(h)];
    return {clamp01(values[order[0]]),clamp01(values[order[1]]),clamp01(values[order[2]])};
}

double contrast(Color a, Color b) {
    const auto i=y(a), j=y(b);
    return (std::max(i,j)+.05)/(std::min(i,j)+.05);
}

std::string color_hex(Color c) {
    char text[8];
    std::snprintf(text,sizeof(text),"#%02X%02X%02X",byte(c.r),byte(c.g),byte(c.b));
    return text;
}

std::string color_text(Color c, unsigned format) {
    if (format==0) return color_hex(c);
    char text[64];
    if (format==1)
        std::snprintf(text,sizeof(text),"rgb(%d, %d, %d)",byte(c.r),byte(c.g),byte(c.b));
    else {
        const auto value=to_hsl(c);
        std::snprintf(text,sizeof(text),"hsl(%d, %d%%, %d%%)",int(std::lround(value.h))%360,
                      int(std::lround(100*value.s)),int(std::lround(100*value.l)));
    }
    return text;
}

std::optional<Color> parse_color(std::string_view input) {
    const auto start=input.find_first_not_of(" \t\r\n");
    if (start==input.npos || input.size()>100) return std::nullopt;
    std::string text(input.substr(start,input.find_last_not_of(" \t\r\n")-start+1));
    if ((text.size()==6 || (text.size()==7 && text[0]=='#')) &&
        text.find_first_not_of("0123456789ABCDEFabcdef",text[0]=='#' ? 1 : 0)==text.npos) {
        auto number=std::stoul(text[0]=='#' ? text.substr(1) : text,nullptr,16);
        return Color{(number>>16)/255.,((number>>8)&255)/255.,(number&255)/255.};
    }
    static const std::regex triplet(R"(^(rgb|hsl)\(\s*(-?\d+(?:\.\d+)?)\s*,\s*(\d+(?:\.\d+)?)(%?)\s*,\s*(\d+(?:\.\d+)?)(%?)\s*\)$)",std::regex::icase);
    std::smatch m;
    if (!std::regex_match(text,m,triplet)) return std::nullopt;
    auto parse_double = [](const std::string& s, double& out) -> bool {
        if (s.empty()) return false;
        size_t i = 0;
        bool neg = false;
        if (s[i] == '-') { neg = true; ++i; }
        if (i >= s.size() || !std::isdigit(static_cast<unsigned char>(s[i]))) return false;
        double val = 0.0;
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
            val = val * 10.0 + static_cast<double>(s[i++] - '0');
        }
        if (i < s.size() && s[i] == '.') {
            ++i;
            if (i >= s.size() || !std::isdigit(static_cast<unsigned char>(s[i]))) return false;
            double frac = 0.1;
            while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
                val += static_cast<double>(s[i++] - '0') * frac;
                frac *= 0.1;
            }
        }
        if (i != s.size()) return false;
        out = neg ? -val : val;
        return std::isfinite(out);
    };
    double a = 0, b = 0, c = 0;
    if (!parse_double(m[2].str(), a) || !parse_double(m[3].str(), b) || !parse_double(m[5].str(), c)) {
        return std::nullopt;
    }
    const bool hsl=m[1].str()[0]=='h'||m[1].str()[0]=='H';
    if (hsl && m[4]=="%" && m[6]=="%" && b<=100 && c<=100) return from_hsl({a,b/100,c/100});
    if (!hsl && m[4].length()==0 && m[6].length()==0 && a>=0 && a<=255 && b<=255 && c<=255)
        return Color{a/255,b/255,c/255};
    return std::nullopt;
}

Palette generate_palette(const PaletteDraft& draft) {
    Palette p;
    auto base=to_oklch(draft.accent), other=to_oklch(draft.secondary);
    base.h=wrap(base.h+draft.hue); other.h=wrap(other.h+draft.hue);
    const auto adjustment=std::clamp(draft.brightness,-.22,.22);
    const auto chroma=std::clamp(base.c*draft.saturation,0.,.27);
    const auto dark=[&](double l,double c,double hue) {
        return from_oklch({l+adjustment*.42, std::min(.055,chroma*c),hue});
    };
    const auto accent=[&](double l,double c,double hue) {
        return from_oklch({std::clamp(l+adjustment,.57,.97), std::clamp(c,0.,.29),hue});
    };
    const auto h=base.h;
    p[Token::Background]=dark(.185,.21,h);
    p[Token::Sidebar]=dark(.216,.24,h);
    p[Token::Surface]=dark(.253,.29,h);
    p[Token::SurfaceHover]=dark(.310,.36,h);
    p[Token::Border]=dark(.39,.55,h);
    p[Token::Accent]=accent(std::clamp(base.l,.72,.84),chroma,h);
    p[Token::AccentHover]=accent(std::clamp(base.l+.07,.79,.91),chroma*.88,h);
    p[Token::AccentSecondary]=accent(std::clamp(other.l,.84,.93),other.c*draft.saturation*.72,other.h);
    p[Token::AccentGlow]=from_oklch({.42+adjustment*.35, std::min(.13,chroma*.74),h});
    p[Token::TextPrimary]=from_oklch({.965,.012,h});
    p[Token::TextSecondary]=from_oklch({.76,.024,h});
    p[Token::TextOnAccent]=from_oklch({.155,.018,h});
    p[Token::ParticleColor]=mix(p[Token::Accent],p[Token::AccentSecondary],.55);
    p[Token::GradientStart]=dark(.225,.27,h);
    p[Token::GradientEnd]=dark(.173,.21,other.h);
    for (auto [token,color]:draft.overrides) {
        if (draft.hue!=0 || draft.saturation!=1 || adjustment!=0) {
            auto adjusted=to_oklch(color);
            adjusted.h=wrap(adjusted.h+draft.hue);
            adjusted.c=std::clamp(adjusted.c*draft.saturation,0.,.31);
            const bool background=std::find(std::begin(dark_tokens),std::end(dark_tokens),token)!=std::end(dark_tokens);
            adjusted.l=clamp01(adjusted.l+adjustment*(background?.42:.8));
            color=from_oklch(adjusted);
        }
        p[token]=color;
    }
    p.glow=std::clamp(draft.glow,0.,2.);
    p.particles=draft.particles;
    return readable(p);
}

Palette neutral_palette() { return generate_palette(PaletteDraft{}); }

Palette interpolate_palette(const Palette& a, const Palette& b, double f) {
    Palette p;
    for (size_t i=0;i<p.colors.size();++i) p.colors[i]=mix(a.colors[i],b.colors[i],f);
    p.glow=std::lerp(a.glow,b.glow,f);
    p.particles=f<.5?a.particles:b.particles;
    return readable(p);
}

PaletteAnalysis analyze_sprite(const QImage& input) {
    PaletteAnalysis result;
    if (input.isNull()) return result;
    const QImage image = (input.format() == QImage::Format_RGBA8888)
        ? input
        : input.convertToFormat(QImage::Format_RGBA8888);
    const int w=image.width(), h=image.height();
    const int stride=image.bytesPerLine(), n=4;
    const auto* pixels=image.constBits();
    const bool alpha=true;
    const int step=std::max(1,std::max(w,h)/160);
    struct Bin { Color sum; double weight{}; };
    std::map<int,Bin> bins;
    for (int row=step/2;row<h;row+=step) {
        for (int col=step/2;col<w;col+=step) {
            const auto* p=pixels+row*stride+col*n;
            if ((alpha && p[3]<105) || std::max({p[0],p[1],p[2]})<38) continue;
            const double opacity=alpha?p[3]/255.:1.;
            const double dx=2.*col/w-1, dy=2.*row/h-1;
            const double weight=opacity*opacity*(1.15-.15*(dx*dx+dy*dy));
            auto& bin=bins[((p[0]>>4)<<8)|((p[1]>>4)<<4)|(p[2]>>4)];
            bin.weight+=weight;
            bin.sum.r+=weight*p[0]/255.; bin.sum.g+=weight*p[1]/255.; bin.sum.b+=weight*p[2]/255.;
        }
    }
    std::vector<Sample> samples;
    for (const auto& [key,bin]:bins) {
        const auto color=lab({bin.sum.r/bin.weight,bin.sum.g/bin.weight,bin.sum.b/bin.weight});
        if (color.l>=.205) samples.push_back({color,bin.weight});
    }
    if (samples.empty()) return result;
    const auto frequency=[](const Sample& s) { return s.weight*salience(lch(s.color)); };
    const auto first=std::max_element(samples.begin(),samples.end(),[&](const auto& a,const auto& b) {
        return frequency(a)<frequency(b);
    });
    std::vector<Cluster> clusters{{first->color}};
    while (clusters.size()<std::min<size_t>(8,samples.size())) {
        const Sample* winner=nullptr;
        double best=0;
        for (const auto& sample:samples) {
            double nearest=1;
            for (const auto& group:clusters) nearest=std::min(nearest,distance(sample.color,group.color));
            const auto score=nearest*std::sqrt(frequency(sample));
            if (score>best && nearest>.00022) { best=score; winner=&sample; }
        }
        if (!winner) break;
        clusters.push_back({winner->color});
    }
    for (int iteration=0;iteration<12;++iteration) {
        std::vector<Lab> sums(clusters.size());
        for (auto& group:clusters) group.weight=0;
        for (const auto& sample:samples) {
            const auto nearest=std::min_element(clusters.begin(),clusters.end(),[&](const auto& a,const auto& b) {
                return distance(sample.color,a.color)<distance(sample.color,b.color);
            });
            nearest->weight+=sample.weight;
            sums[nearest-clusters.begin()]=sums[nearest-clusters.begin()]+sample.color*sample.weight;
        }
        for (size_t i=0;i<clusters.size();++i)
            if (clusters[i].weight>0) clusters[i].color=sums[i]*(1./clusters[i].weight);
    }
    for (auto& group:clusters) group.score=std::pow(group.weight,.59)*salience(lch(group.color));
    std::stable_sort(clusters.begin(),clusters.end(),[](const auto& a,const auto& b){ return a.score>b.score; });
    for (const auto& group:clusters) {
        if (group.weight>0) result.candidates.push_back(from_oklch(lch(group.color)));
    }
    if (result.candidates.empty()) return result;
    const auto main=lch(clusters[0].color);
    result.draft.accent=result.candidates.front();
    auto secondary=Oklch{.88,std::max(.03,main.c*.45),wrap(main.h+35)};
    double best=0;
    for (size_t i=1;i<clusters.size();++i) {
        const auto c=lch(clusters[i].color);
        const auto delta=std::abs(std::remainder(c.h-main.h,360.));
        if (c.c<.028 || distance(clusters[i].color,clusters[0].color)<.003) continue;
        const double score=clusters[i].score*(.50+std::min(delta,105.)/105.);
        if (score>best) { best=score; secondary=c; }
    }
    result.draft.secondary=from_oklch(secondary);
    return result;
}

std::filesystem::path sprite_frame_path(std::string_view directory,std::string_view state) {
    if (directory.empty()) return {};
    std::error_code ec;
    std::filesystem::path best;
    const std::regex pattern("^"+std::string(state=="idle"?"(idle|ilde)":state=="drag"?"(drag|drug)":state)+
                             R"((_\d+)?\.(png|webp|jpg|jpeg|gif)$)",std::regex::icase);
    for (std::filesystem::directory_iterator it(directory,ec),end; !ec&&it!=end;it.increment(ec)) {
        std::error_code check;
        if (it->is_regular_file(check) && std::regex_match(it->path().filename().string(),pattern) &&
            (best.empty() || it->path()<best)) best=it->path();
    }
    return best;
}

nlohmann::json draft_to_json(const PaletteDraft& draft) {
    auto tokens=json::object();
    for (auto [token,color]:draft.overrides) tokens[token_names[static_cast<size_t>(token)]]=color_hex(color);
    return {{"accent",color_hex(draft.accent)},{"secondary",color_hex(draft.secondary)},{"hue",draft.hue},
            {"saturation",draft.saturation},{"brightness",draft.brightness},{"glow",draft.glow},
            {"particleStyle",particle_string(draft.particles)},{"tokens",std::move(tokens)}};
}

std::optional<PaletteDraft> draft_from_json(const nlohmann::json& data) {
    if (!data.is_object()) return std::nullopt;
    const auto read_color=[&](const auto& object,const auto& key) -> std::optional<Color> {
        const auto it=object.find(key);
        return it!=object.end()&&it->is_string()?parse_color(it->template get_ref<const std::string&>()):std::nullopt;
    };
    const auto main=read_color(data,"accent"), secondary=read_color(data,"secondary");
    if (!main||!secondary) return std::nullopt;
    PaletteDraft draft;
    draft.accent=*main;draft.secondary=*secondary;
    const auto number=[&](const char* name,double fallback,double low,double high) {
        auto it=data.find(name);
        return it!=data.end()&&it->is_number()?std::clamp(it->get<double>(),low,high):fallback;
    };
    draft.hue=number("hue",0,-180,180);
    draft.saturation=number("saturation",1,0,2);
    draft.brightness=number("brightness",0,-.22,.22);
    draft.glow=number("glow",1,0,2);
    if (auto style=data.find("particleStyle");style!=data.end()) {
        if (*style=="orbit") draft.particles=ParticleStyle::Orbit;
        if (*style=="stars") draft.particles=ParticleStyle::Stars;
    }
    if (auto tokens=data.find("tokens");tokens!=data.end()&&tokens->is_object()) {
        for (size_t i=0;i<token_names.size();++i) {
            const auto field=tokens->find(token_names[i]);
            if (field==tokens->end()) continue;
            const auto color=read_color(*tokens,token_names[i]);
            if (!color) return std::nullopt;
            draft.overrides.emplace(static_cast<Token>(i),*color);
        }
    }
    return draft;
}

} // namespace aigirl
