#pragma once
// Native process-level measurements, used by the console audit only.
#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <psapi.h>
#elif JUCE_MAC
 #include <sys/resource.h>
 #include <mach/mach.h>
 #include <libproc.h>
 #include <unistd.h>
#endif
struct LBAuditProcessMetrics {
    bool ok=false,ioOk=false;
    double cpuSeconds=0;
    std::uint64_t rssBytes=0,peakRssBytes=0,ioReadBytes=0,ioWriteBytes=0;
};
static LBAuditProcessMetrics lbAuditProcessMetrics(){
    LBAuditProcessMetrics m;
#if JUCE_WINDOWS
    auto process=GetCurrentProcess();
    FILETIME created{},exited{},kernel{},user{};
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb=sizeof(memory);
    const auto ticks=[](const FILETIME& t){return (std::uint64_t(t.dwHighDateTime)<<32)|std::uint64_t(t.dwLowDateTime);};
    if(GetProcessTimes(process,&created,&exited,&kernel,&user)&&GetProcessMemoryInfo(process,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),sizeof(memory))){
        m.cpuSeconds=double(ticks(kernel)+ticks(user))/1.e7;
        m.rssBytes=memory.WorkingSetSize;m.peakRssBytes=memory.PeakWorkingSetSize;m.ok=true;
    }
    IO_COUNTERS io{};
    if(GetProcessIoCounters(process,&io)){m.ioReadBytes=io.ReadTransferCount;m.ioWriteBytes=io.WriteTransferCount;m.ioOk=true;}
#elif JUCE_MAC
    struct rusage usage{};
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count=MACH_TASK_BASIC_INFO_COUNT;
    if(getrusage(RUSAGE_SELF,&usage)==0&&task_info(mach_task_self(),MACH_TASK_BASIC_INFO,reinterpret_cast<task_info_t>(&info),&count)==KERN_SUCCESS){
        const auto seconds=[](const timeval& t){return double(t.tv_sec)+double(t.tv_usec)/1.e6;};
        m.cpuSeconds=seconds(usage.ru_utime)+seconds(usage.ru_stime);
        m.rssBytes=info.resident_size;m.peakRssBytes=usage.ru_maxrss;m.ok=true;
    }
    rusage_info_v2 io{};
    if(proc_pid_rusage(getpid(),RUSAGE_INFO_V2,reinterpret_cast<rusage_info_t*>(&io))==0){m.ioReadBytes=io.ri_diskio_bytesread;m.ioWriteBytes=io.ri_diskio_byteswritten;m.ioOk=true;}
#endif
    return m;
}
