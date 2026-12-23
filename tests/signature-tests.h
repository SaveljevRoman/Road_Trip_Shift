#pragma once
static unsigned char *signature_fixture(uint32_t shift) {
    auto memory=(unsigned char*)VirtualAlloc(nullptr,0x20000,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);assert(memory);
    auto dos=(IMAGE_DOS_HEADER*)memory;dos->e_magic=IMAGE_DOS_SIGNATURE;dos->e_lfanew=0x100;
    auto nt=(IMAGE_NT_HEADERS64*)(memory+0x100);nt->Signature=IMAGE_NT_SIGNATURE;
    nt->FileHeader.Machine=IMAGE_FILE_MACHINE_AMD64;nt->FileHeader.NumberOfSections=1;
    nt->FileHeader.SizeOfOptionalHeader=sizeof(IMAGE_OPTIONAL_HEADER64);
    nt->OptionalHeader.Magic=IMAGE_NT_OPTIONAL_HDR64_MAGIC;nt->OptionalHeader.SizeOfImage=0x20000;
    auto section=IMAGE_FIRST_SECTION(nt);section->VirtualAddress=0x1000+shift;
    section->Misc.VirtualSize=0x4000;section->Characteristics=IMAGE_SCN_MEM_EXECUTE|IMAGE_SCN_MEM_READ;
    auto put_relative=[&](uint32_t rva,unsigned offset,unsigned length,uint32_t target) {
        int32_t relative=(int32_t)target-(int32_t)(rva+length);memcpy(memory+rva+offset,&relative,4);
    };
    for(unsigned i=0;i<11;i++) {
        const auto &sig=roadtrip::read_signatures[i];
        roadtrip::InstructionPattern pattern;assert(pattern.parse(sig.pattern));
        uint32_t at=section->VirtualAddress+i*0x100;
        for(unsigned n=0;n<pattern.length;n++)memory[at+n]=pattern.fixed[n]?pattern.bytes[n]:(unsigned char)(17+i);
        put_relative(at+sig.call_offset,1,5,section->VirtualAddress+(0x3000+(shift?0x70:0)));
        put_relative(at,3,7,0x10000+(shift?0x1900:0));
    }
    return memory;
}
static void test_reinit(){
    auto fixture=signature_fixture(0);
    const auto base_image=(uintptr_t)fixture;
    assert(install_hooks(base_image));
    auto page=thunks;
    auto reader=original_reader;
    auto foreign=patches[0].rva;
    fixture[foreign]^=1;
    unsigned char other=fixture[foreign];
    assert(!restore() && applied && fixture[foreign]==other);
    memcpy(fixture+foreign,patches[0].old,patches[0].n);
    assert(restore() && !applied);
    assert(install_hooks(base_image));
    auto used=thunk_memory.used;
    auto n=thunk_memory.allocations;
    DWORD before=0,after=0;
    assert(GetProcessHandleCount(GetCurrentProcess(),&before));
    for(unsigned i=0;i<32;++i){
        scs_telemetry_shutdown();
        assert(applied==0 && !thunk_memory.free_failures);
        assert(install_hooks(base_image));
        assert(thunks==page && thunk_memory.used==used && thunk_memory.allocations==n);
        assert(thunk_memory.committed_bytes()==thunk_memory.page_size);
        assert(!install_hooks(base_image)); // active hooks stay intact
    }
    scs_telemetry_shutdown();
    auto shifted=signature_fixture(0x5000);
    assert(!install_hooks((uintptr_t)shifted) && !applied);
    assert(original_reader==reader);
    assert(VirtualFree(shifted,0,MEM_RELEASE));
    const auto byte=patches[0].rva;
    fixture[byte]^=1;
    assert(!install_hooks(base_image) && !applied);
    fixture[byte]^=1;
    assert(install_hooks(base_image));
    scs_telemetry_shutdown();
    for(unsigned i=0;i<16;++i){
        assert(binding_worker.start({},[](roadtrip::BindingSource &){return roadtrip::BindingLoad{};}));
        binding_worker.request();
        assert(binding_worker.stop(2000));
    }
    assert(!binding_worker.live_threads && !clutch_report.writer.live_threads);
    assert(GetProcessHandleCount(GetCurrentProcess(),&after) && after<=before);
    printf("PASS: 32 hook reinstalls on synthetic PE, one %llu-byte immutable page, threads 0, handles %lu -> %lu\n",
           (unsigned long long)thunk_memory.committed_bytes(),before,after);
    thunk_memory.published=false; // never called in this synthetic fixture
    assert(thunk_memory.reset() && !thunk_memory.free_failures);
    assert(VirtualFree(fixture,0,MEM_RELEASE));
}
static void test_owned_memory(){
    roadtrip::ThunkMemory mem;
    assert(mem.reserve_near((uintptr_t)&test_owned_memory));
    auto page=mem.data;
    mem.published=true;
    for(int i=0;i<32;++i){
        assert(mem.reset());
        assert(mem.data==page && mem.committed_bytes()==mem.page_size && mem.allocations==1);
        assert(!mem.take(10)); // published code can no longer be changed
    }
    mem.published=false; // artificial fixture only
    assert(mem.reset() && !mem.committed_bytes() && !mem.free_failures);
}
static void test_signature_resolution() {
    roadtrip::NativeSites empty;
    assert(!roadtrip::resolve_native_sites(0,empty));
    auto first=signature_fixture(0);auto shifted=signature_fixture(0x5000);
    roadtrip::NativeSites a,b;
    assert(roadtrip::resolve_native_sites((uintptr_t)first,a));
    assert(roadtrip::resolve_native_sites((uintptr_t)shifted,b));
    assert(a.reader+0x5070==b.reader && a.variable+0x1900==b.variable);
    for(unsigned i=0;i<11;i++)assert(a.reads[i]+0x5000==b.reads[i]);
    for(unsigned i=0;i<7;i++)assert(a.compares[i]+0x5000==b.compares[i]);

    first[0x40]^=0x7F; // unrelated bytes do not affect compatibility
    assert(roadtrip::resolve_native_sites((uintptr_t)first,a));
    unsigned char saved=first[0x1000];first[0x1000]=0x90;
    assert(!roadtrip::resolve_native_sites((uintptr_t)first,b));first[0x1000]=saved;
    roadtrip::InstructionPattern pattern;assert(pattern.parse(roadtrip::read_signatures[0].pattern));
    memcpy(first+0x4800,first+0x1000,pattern.length);
    assert(!roadtrip::resolve_native_sites((uintptr_t)first,b)); // ambiguous match
    memset(first+0x4800,0,pattern.length);
    int32_t relative;memcpy(&relative,first+a.reads[0]+1,4);int32_t altered=relative+0x40;
    memcpy(first+a.reads[0]+1,&altered,4);assert(!roadtrip::resolve_native_sites((uintptr_t)first,b));
    memcpy(first+a.reads[0]+1,&relative,4);
    DWORD old=0;assert(VirtualProtect(first+0x1000,4096,PAGE_NOACCESS,&old));
    assert(!roadtrip::resolve_native_sites((uintptr_t)first,b));
    DWORD ignored=0;assert(VirtualProtect(first+0x1000,4096,old,&ignored));
    assert(roadtrip::resolve_native_sites((uintptr_t)first,b));
    VirtualFree(first,0,MEM_RELEASE);VirtualFree(shifted,0,MEM_RELEASE);
    std::puts("PASS: all 18 sites relocate with code/data/functions; no hash restriction; missing/ambiguous/inconsistent/unreadable patterns refuse safely.");
}
