#pragma once
#include "MultiMicTake.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <map>
#include <tuple>
#include <regex>
#include <vector>
#include <algorithm>

namespace lb::multimic {
// Offline-only staging index. File names assert capture identity, not acoustic alignment.
using RoleMask=std::uint16_t;
constexpr RoleMask roleBit(Role role) noexcept {
    const auto index=static_cast<unsigned>(role);
    return index<capacity?static_cast<RoleMask>(1u<<index):0;
}
constexpr RoleMask supportedRoles=static_cast<RoleMask>((1u<<capacity)-1u);
struct IndexedTake {
    Take take{};
    std::array<juce::File,capacity> files{};
    std::uint64_t decodedBytes=0;
};
enum class ImportStatus { valid, invalidPlan, empty, tooManyFiles, invalidName,
    unexpectedRole, duplicateStem, missingStem, unreadable, invalidMetadata, sizeLimit };
struct ImportResult {
    ImportStatus status=ImportStatus::empty;
    std::vector<IndexedTake> takes;
    juce::String diagnostic;
};
inline ImportResult importIndex(const juce::Array<juce::File>& files,RoleMask expected,
                                juce::AudioFormatManager& formats) {
    auto fail=[](ImportStatus status,const juce::String& diagnostic){
        ImportResult result;result.status=status;result.diagnostic=diagnostic;return result;
    };
    if(expected==0||(expected&~supportedRoles)!=0||
       ((expected&roleBit(Role::legacyStereo))!=0&&expected!=roleBit(Role::legacyStereo)))
        return fail(ImportStatus::invalidPlan,"invalid microphone role set");
    if(files.isEmpty())return fail(ImportStatus::empty,"no audio files");
    constexpr int maxFiles=32768;
    if(files.size()>maxFiles)return fail(ImportStatus::tooManyFiles,"file count limit");
    using Key=std::tuple<int,int,int>;
    struct Pending { RoleMask mask=0;std::array<juce::File,capacity> files{}; };
    std::map<Key,Pending> pending;
    const std::regex pattern(R"(^(\d{1,3})_v(\d{3})_rr(\d{2})_(stereo|close1|close2|ohl|ohr|rooml|roomr|aux)\.(wav|flac|aif|aiff)$)",
                             std::regex::icase);
    const std::array<const char*,capacity> names{{"stereo","close1","close2","ohl","ohr","rooml","roomr","aux"}};
    for(const auto& file:files){
        const auto name=file.getFileName().toLowerCase().toStdString();
        std::smatch m;
        if(!std::regex_match(name,m,pattern))return fail(ImportStatus::invalidName,file.getFileName());
        const int note=std::stoi(m[1].str()),velocity=std::stoi(m[2].str()),rr=std::stoi(m[3].str());
        if(note>127||velocity<1||velocity>127||rr<1||rr>32)
            return fail(ImportStatus::invalidName,file.getFileName());
        const auto role=std::find_if(names.begin(),names.end(),[&](const char* n){return m[4].str()==n;});
        if(role==names.end())return fail(ImportStatus::invalidName,file.getFileName());
        const auto index=static_cast<std::size_t>(role-names.begin());
        const auto bit=roleBit(static_cast<Role>(index));
        if((expected&bit)==0)return fail(ImportStatus::unexpectedRole,file.getFileName());
        auto& strike=pending[Key{note,velocity,rr}];
        if((strike.mask&bit)!=0)return fail(ImportStatus::duplicateStem,file.getFileName());
        strike.mask=static_cast<RoleMask>(strike.mask|bit);
        strike.files[index]=file;
    }
    ImportResult result;result.takes.reserve(pending.size());
    for(const auto& pair:pending){
        const auto& key=pair.first;const auto& strike=pair.second;
        if(strike.mask!=expected)return fail(ImportStatus::missingStem,
            "incomplete strike "+juce::String(std::get<0>(key))+"/"+juce::String(std::get<1>(key))+"/"+juce::String(std::get<2>(key)));
        IndexedTake entry;
        entry.take.note=static_cast<std::uint8_t>(std::get<0>(key));
        entry.take.velocity=static_cast<std::uint8_t>(std::get<1>(key));
        entry.take.roundRobin=static_cast<std::uint8_t>(std::get<2>(key));
        for(std::size_t role=0;role<capacity;++role){
            if((strike.mask&roleBit(static_cast<Role>(role)))==0)continue;
            const auto& file=strike.files[role];
            if(!file.existsAsFile())return fail(ImportStatus::unreadable,file.getFileName());
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
            if(!reader)return fail(ImportStatus::unreadable,file.getFileName());
            if(!std::isfinite(reader->sampleRate)||reader->sampleRate<8000.||reader->sampleRate>192000.||
               reader->numChannels<1||reader->numChannels>2||reader->lengthInSamples<=0)
                return fail(ImportStatus::invalidMetadata,file.getFileName());
            // Bound duration before calculating a decoded-memory estimate. No PCM allocation here.
            if(reader->lengthInSamples>reader->sampleRate*30.)
                return fail(ImportStatus::sizeLimit,file.getFileName());
            const auto pos=entry.take.count++;
            entry.take.stems[pos]={static_cast<Role>(role),static_cast<int>(reader->numChannels),
                reader->sampleRate,static_cast<std::int64_t>(reader->lengthInSamples),0};
            entry.files[pos]=file;
            entry.decodedBytes+=static_cast<std::uint64_t>(reader->lengthInSamples)*reader->numChannels*sizeof(float);
        }
        if(validate(entry.take)!=Status::valid)return fail(ImportStatus::invalidMetadata,"incompatible strike metadata");
        result.takes.push_back(std::move(entry));
    }
    result.status=ImportStatus::valid;
    return result;
}
} // namespace lb::multimic
