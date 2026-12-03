#pragma once
#include "MultiMicPoly.h"

namespace lb::multimic {
// Explicit audit-only bank reference manifest. No embedded PCM or host state
// changes; paths are absolute and local. All parsing, file access and
// validation happen on a quiescent preparation thread.
struct BankManifest {
    std::vector<IndexedTake> takes;
    Routes routes{};
    int attack=65536,page=16384;
    bool expanded=false;
    std::uint64_t budget=256ull*1024*1024;
};
inline std::unique_ptr<juce::XmlElement> saveBankManifest(const BankManifest& bank){
    if(!validRoutes(bank.routes)||!planCache(bank.takes,bank.attack,bank.page,bank.budget,bank.expanded).slots)return {};
    auto xml=std::make_unique<juce::XmlElement>("LibertyMultimicBank");
    xml->setAttribute("version",1);xml->setAttribute("attack",bank.attack);xml->setAttribute("page",bank.page);
    xml->setAttribute("expanded",bank.expanded?1:0);xml->setAttribute("budget",juce::String(static_cast<juce::int64>(bank.budget)));
    for(std::size_t i=0;i<capacity;++i){
        auto* route=xml->createNewChildElement("Route");route->setAttribute("index",static_cast<int>(i));
        const auto& m=bank.routes[i];route->setAttribute("ll",static_cast<double>(m.ll));
        route->setAttribute("lr",static_cast<double>(m.lr));route->setAttribute("rl",static_cast<double>(m.rl));route->setAttribute("rr",static_cast<double>(m.rr));
    }
    for(const auto& item:bank.takes){
        const auto& t=item.take;
        if(t.stems[0].role==Role::legacyStereo)return {};
        auto* node=xml->createNewChildElement("Take");node->setAttribute("note",static_cast<int>(t.note));
        node->setAttribute("velocity",static_cast<int>(t.velocity));node->setAttribute("rr",static_cast<int>(t.roundRobin));
        for(std::size_t i=0;i<t.count;++i){
            const auto& stem=t.stems[i];const auto& file=item.files[i];
            if(!file.existsAsFile())return {};
            auto* child=node->createNewChildElement("Stem");
            child->setAttribute("role",static_cast<int>(stem.role));child->setAttribute("channels",stem.channels);
            child->setAttribute("rate",stem.rate);child->setAttribute("frames",juce::String(static_cast<juce::int64>(stem.frames)));
            child->setAttribute("origin",juce::String(static_cast<juce::int64>(stem.origin)));
            child->setAttribute("path",file.getFullPathName());child->setAttribute("bytes",juce::String(file.getSize()));
            child->setAttribute("modified",juce::String(file.getLastModificationTime().toMilliseconds()));
        }
    }
    return xml;
}
inline bool loadBankManifest(const juce::XmlElement& xml,juce::AudioFormatManager& formats,BankManifest& output,juce::String& error){
    auto fail=[&](const char* reason){error=reason;return false;};
    if(!xml.hasTagName("LibertyMultimicBank")||xml.getIntAttribute("version",-1)!=1)return fail("unsupported manifest");
    BankManifest staged;
    staged.attack=xml.getIntAttribute("attack",-1);staged.page=xml.getIntAttribute("page",-1);
    const int expanded=xml.getIntAttribute("expanded",-1);
    const auto budget=xml.getStringAttribute("budget").getLargeIntValue();
    if(staged.attack<1||staged.attack>65536||staged.page<1||staged.page>65536||
        (expanded!=0&&expanded!=1)||budget<1||budget>256ll*1024*1024)return fail("invalid cache profile");
    staged.expanded=expanded!=0;staged.budget=static_cast<std::uint64_t>(budget);
    std::array<bool,capacity> seen{};
    for(auto* node=xml.getFirstChildElement();node;node=node->getNextElement()){
        if(node->hasTagName("Route")){
            const int i=node->getIntAttribute("index",-1);
            if(i<0||i>=static_cast<int>(capacity)||seen[static_cast<std::size_t>(i)])return fail("invalid route index");
            for(const auto* key:{"ll","lr","rl","rr"})if(!node->hasAttribute(key))return fail("missing route");
            const double bad=std::numeric_limits<double>::quiet_NaN();
            staged.routes[static_cast<std::size_t>(i)]={static_cast<float>(node->getDoubleAttribute("ll",bad)),
                static_cast<float>(node->getDoubleAttribute("lr",bad)),static_cast<float>(node->getDoubleAttribute("rl",bad)),
                static_cast<float>(node->getDoubleAttribute("rr",bad))};
            seen[static_cast<std::size_t>(i)]=true;continue;
        }
        if(!node->hasTagName("Take")||staged.takes.size()>=PolyStream::maxStrikes)return fail("invalid take count");
        const int note=node->getIntAttribute("note",-1),velocity=node->getIntAttribute("velocity",-1),rr=node->getIntAttribute("rr",-1);
        if(note<0||note>127||velocity<1||velocity>127||rr<1||rr>32)return fail("invalid take identity");
        for(const auto& prior:staged.takes)if(prior.take.note==note&&prior.take.velocity==velocity&&prior.take.roundRobin==rr)
            return fail("duplicate take identity");
        IndexedTake item;auto& t=item.take;t.note=static_cast<std::uint8_t>(note);t.velocity=static_cast<std::uint8_t>(velocity);t.roundRobin=static_cast<std::uint8_t>(rr);
        for(auto* child=node->getFirstChildElement();child;child=child->getNextElement()){
            if(!child->hasTagName("Stem")||t.count>=capacity)return fail("invalid stem count");
            const int role=child->getIntAttribute("role",-1),channels=child->getIntAttribute("channels",-1);
            const double rate=child->getDoubleAttribute("rate",0.);
            const auto frames=child->getStringAttribute("frames").getLargeIntValue();
            if(role<1||role>=static_cast<int>(capacity)||channels<1||channels>2||!std::isfinite(rate)||rate<8000.||rate>192000.||
                frames<1||frames>rate*30.||!child->hasAttribute("origin"))return fail("invalid stem metadata");
            const auto origin=child->getStringAttribute("origin").getLargeIntValue();
            const auto path=child->getStringAttribute("path");
            if(!juce::File::isAbsolutePath(path))return fail("invalid file path");
            const juce::File file(path);
            if(!file.existsAsFile()){error="missing audio file: "+file.getFileName();return false;}
            if(!child->hasAttribute("bytes")||!child->hasAttribute("modified")||
                file.getSize()!=child->getStringAttribute("bytes").getLargeIntValue()||
                file.getLastModificationTime().toMilliseconds()!=child->getStringAttribute("modified").getLargeIntValue())
                return fail("audio file fingerprint changed");
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
            if(!reader||reader->numChannels!=static_cast<unsigned>(channels)||reader->sampleRate!=rate||reader->lengthInSamples!=frames)
                return fail("audio metadata changed");
            const auto i=t.count++;t.stems[i]={static_cast<Role>(role),channels,rate,frames,origin};item.files[i]=file;
            item.decodedBytes+=static_cast<std::uint64_t>(frames)*channels*sizeof(float);
        }
        if(validate(t)!=Status::valid)return fail("unsynchronized take");
        staged.takes.push_back(std::move(item));
    }
    for(bool present:seen)if(!present)return fail("missing route index");
    if(!validRoutes(staged.routes)||!planCache(staged.takes,staged.attack,staged.page,staged.budget,staged.expanded).slots)
        return fail("bank exceeds budget or invalid metadata");
    output=std::move(staged);error.clear();return true;
}
} // namespace lb::multimic
