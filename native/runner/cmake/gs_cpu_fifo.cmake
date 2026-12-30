include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/pinned_patch.cmake")

function(drakengard_fifo_declaration variable header)
    set(src "${${variable}}")
    drakengard_replace_pinned(src "#include <array>" "#include <array>\n#include \"${header}\"" "GS FIFO declarations")
    drakengard_replace_pinned(src "    GSCpuBackend();" [=[    GSCpuBackend();
    ~GSCpuBackend() override;
    void BindCpuFrontend(const void* frontend,bool released=false) { m_drawFifo.setFrontend(frontend,released); }
    void DrainCpuCommands(drakengard::Vif1FifoSite site=drakengard::Vif1FifoSite::Other) const { m_drawFifo.drain(site); }
    drakengard::GsFifoTransferView GetHistoryTransfer() const;
    drakengard::GsCpuDrawFifo::Stats CpuFifoStats() const { return m_drawFifo.stats(); }
    drakengard::GsCpuDrawFifo::PacketScope BeginDrawPacketScope() noexcept {
        return drakengard::GsCpuDrawFifo::PacketScope(CanQueueCpuCommand() ? &m_drawFifo : nullptr, this);
    }
    bool SubmitInPacket(const GSPrimitiveBatch& batch) noexcept {
        return m_drawFifo.submitBatchInPacket(batch);
    }]=] "GS CPU ordering interface")
    drakengard_replace_pinned(src "    drakengard::GsCpuRowsOwner m_cpuRows;" [=[    drakengard::GsCpuRowsOwner m_cpuRows;
    std::atomic<drakengard::GsFifoTransferView> m_historyTransfer{{3,0}};
    drakengard::GsCpuDrawFifo m_drawFifo;
    friend class GS;
    std::atomic<drakengard::GsFifoTransferView> m_issuedTransferView{{3,0}};
    std::atomic<uint64_t> m_lastTinyTicket{};
    mutable uint64_t m_confirmedTinyTicket{};
    bool m_tinyExpectingImage{};
    drakengard::GsFifoTransferView HistoryAtIssue() const noexcept;
    void PublishTransferAtIssue(uint64_t,drakengard::GsFifoTransferView);
    void ConfirmTinyTransfers() const;
    void ConfirmTinyResult(uint32_t direction,uint32_t pixels) const;
    void BeginTransferImmediate(const GSTransferCommand&);
    void UploadImageImmediate(const uint8_t*,uint32_t);
    static void ReleaseCpuBacking(void* backend);
    bool CanQueueCpuCommand() const;
    static void ExecuteCpuCommand(void*, const drakengard::GsFifoCommand&);
    void SubmitImmediate(const GSPrimitiveBatch&, bool callerHooks);
    void LoadClutImmediate(const GSTex0Reg&,const GSTexClutReg&);
    void TextureFlushImmediate();]=] "GS CPU owns and joins FIFO before its raster rows")
    set(${variable} "${src}" PARENT_SCOPE)
endfunction()

function(drakengard_fifo_backend variable)
    set(src "${${variable}}")
    set(anchor "void GSCpuBackend::Submit(const GSPrimitiveBatch &batch)\n{")
    drakengard_replace_pinned(src "${anchor}" [=[GSCpuBackend::~GSCpuBackend()
{
    m_drawFifo.shutdown();
    if (drakengard::GsCpuDrawFifo::requested() && drakengard::gsFrameReplayCapture.ownsVBlank(this))
        drakengard::gsFrameReplayCapture.detachVBlankBackend(this);
}
void GSCpuBackend::ReleaseCpuBacking(void* object)
{
    auto& cpu=*static_cast<GSCpuBackend*>(object);
    std::lock_guard lock(cpu.m_mutex);
    drakengard::gsFrameReplayCapture.detachVBlankBackend(&cpu);
    cpu.m_vram=nullptr;
    cpu.m_vramSize=0;
    cpu.ResetUnlocked();
}
bool GSCpuBackend::CanQueueCpuCommand() const
{
    return drakengard::GsCpuDrawFifo::requested() && drakengard::gsFrameReplayCapture.ownsVBlank(this)
        && !drakengard::GsTextureSnapshotScope::active && !drakengard::gsFragmentProbe
        && !drakengard::caimVifTrace.capturesCurrentGifDraw();
}
void GSCpuBackend::ExecuteCpuCommand(void* ptr,const drakengard::GsFifoCommand& command)
{
    auto& cpu=*static_cast<GSCpuBackend*>(ptr);
    if (const auto* draw=std::get_if<GSPrimitiveBatch>(&command)) cpu.SubmitImmediate(*draw,false);
    else if (const auto* load=std::get_if<drakengard::GsFifoClut>(&command)) cpu.LoadClutImmediate(load->tex,load->clut);
    else if (std::holds_alternative<drakengard::GsFifoTextureFlush>(command)) cpu.TextureFlushImmediate();
    else if (const auto* begin=std::get_if<drakengard::GsFifoTinyBegin>(&command)) {
        cpu.BeginTransferImmediate(begin->transfer);
        cpu.ConfirmTinyResult(0,16);
        drakengard::gsCpuFifoTotals.tinyBegins.fetch_add(1,std::memory_order_relaxed);
    } else {
        const auto& upload=std::get<drakengard::GsFifoTinyUpload>(command);
        cpu.UploadImageImmediate(upload.bytes.data(),uint32_t(upload.bytes.size()));
        cpu.ConfirmTinyResult(3,0);
        drakengard::gsCpuFifoTotals.tinyUploads.fetch_add(1,std::memory_order_relaxed);
    }
}
void GSCpuBackend::Submit(const GSPrimitiveBatch &batch)
{
    if (CanQueueCpuCommand() && m_drawFifo.submitBatch(this,ExecuteCpuCommand,batch)) return;
    DrainCpuCommands();
    SubmitImmediate(batch,true);
}
void GSCpuBackend::SubmitImmediate(const GSPrimitiveBatch &batch,bool callerHooks)
{]=] "route actual CPU draw through optional FIFO")
    drakengard_replace_pinned(src "    drakengard::caimVifTrace.draw(batch);" "    if (callerHooks) drakengard::caimVifTrace.draw(batch);" "Caim provenance is read on the EE thread")
    drakengard_replace_pinned(src "void GSCpuBackend::LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &texclut)\n{" [=[void GSCpuBackend::LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &texclut)
{
    if (CanQueueCpuCommand() && m_drawFifo.submit(this,ExecuteCpuCommand,drakengard::GsFifoClut{tex0,texclut})) return;
    DrainCpuCommands();
    LoadClutImmediate(tex0,texclut);
}
void GSCpuBackend::LoadClutImmediate(const GSTex0Reg &tex0, const GSTexClutReg &texclut)
{]=] "order copied CLUT selection with draws")
    drakengard_replace_pinned(src "void GSCpuBackend::TextureFlush()\n{" [=[void GSCpuBackend::TextureFlush()
{
    if (CanQueueCpuCommand() && m_drawFifo.submit(this,ExecuteCpuCommand,drakengard::GsFifoTextureFlush{})) return;
    DrainCpuCommands();
    TextureFlushImmediate();
}
void GSCpuBackend::TextureFlushImmediate()
{]=] "order texture cache flush with draws")
    foreach(signature IN ITEMS "void Reset()" "void Flush()"
            "void Sync(GSSyncReason)" "uint32_t ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const"
            "void WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value)"
            "void SnapshotVram(std::vector<uint8_t> &out) const" "uint32_t ConsumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes)"
            "bool ClearFramebuffer(const GSContext &context, uint32_t rgba)")
        string(REGEX REPLACE "^([^ ]+) (.*)$" "\\1 GSCpuBackend::\\2\n{" anchor "${signature}")
        if(signature MATCHES "^void Reset")
            set(barrier "const auto order=drakengard::GsCpuDrawFifo::tinyOrder();\n    DrainCpuCommands();")
        elseif(signature MATCHES "ReadVram|SnapshotVram|ConsumeLocalToHostBytes")
            set(barrier "DrainCpuCommands(drakengard::Vif1FifoSite::Readback);")
        else()
            set(barrier "DrainCpuCommands();")
        endif()
        drakengard_replace_pinned(src "${anchor}" "${anchor}\n    ${barrier}" "FIFO barrier ${signature}")
    endforeach()
    set(anchor "PresentationFrame GSCpuBackend::Present(const GSPresentationRequest &request)\n{")
    drakengard_replace_pinned(src "${anchor}" "${anchor}\n    auto& capture = drakengard::gsFrameReplayCapture;\n    const auto pmodeEarly = decodePmode(request.pmode);\n    const bool gpuPrimaryHoldOddVBlank =\n        !drakengard::gsProducerVBlankTick &&\n        !drakengard::gsDisplayVBlankInterval &&\n        capture.vblankActive() &&\n        drakengard::gsPictureSourceWide &&\n        !request.hasPreferredSource &&\n        !(pmodeEarly.enableCrt1 && pmodeEarly.enableCrt2) &&\n        drakengard::gsGpuPrimaryRequested() &&\n        drakengard::gsGpuPrimaryArmed.load(std::memory_order_acquire);\n    if (!drakengard::gsDisplayVBlankInterval && !gpuPrimaryHoldOddVBlank)\n        DrainCpuCommands(drakengard::gsProducerVBlankTick ? drakengard::Vif1FifoSite::VBlank : drakengard::Vif1FifoSite::Other);" "wait before producer cut or mutable CPU scanout")
    set(pub "    const drakengard::GsFifoPublishTransfer publish{m_historyTransfer,m_transferState};")
    set(anchor "void GSCpuBackend::ResetUnlocked()\n{")
    drakengard_replace_pinned(src "${anchor}" "${anchor}\n${pub}" "published reset transfer")
    drakengard_replace_pinned(src "    m_transferState.direction = 3u;\n    m_localToHostBuffer.clear();"
        [=[    m_transferState.direction = 3u;
    m_issuedTransferView.store({3,0},std::memory_order_release);
    m_tinyExpectingImage=false;
    // Failed backing release resets this state too. Its unverified ticket
    // remains attached to the public history until the worker confirms it.
    m_localToHostBuffer.clear();]=] "reset provisional transfer state without losing failures")
    set(anchor "GSTransferSnapshot GSCpuBackend::GetTransferSnapshot() const\n{")
    drakengard_replace_pinned(src "${anchor}" "${anchor}\n    const auto order=drakengard::GsCpuDrawFifo::tinyOrder();\n    if (order.owns_lock()) ConfirmTinyTransfers();" "public cursor waits for actual transfer execution")
    drakengard_replace_pinned(src [=[    std::lock_guard<std::mutex> lock(m_mutex);
    drakengard::gsFrameReplayCapture.vramWrite(this);
    m_vram = vram;
    m_vramSize = vramSize;
    ResetUnlocked();]=] [=[    m_drawFifo.bindBacking(this,vram,ReleaseCpuBacking,[&] {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (drakengard::GsCpuDrawFifo::requested() && drakengard::gsFrameReplayCapture.ownsVBlank(this))
            drakengard::gsFrameReplayCapture.detachVBlankBackend(this);
        drakengard::gsFrameReplayCapture.vramWrite(this);
        m_vram = vram;
        m_vramSize = vramSize;
        ResetUnlocked();
    });]=] "serialize actual lifetime changes with every admission and real backend replacement")
    set(anchor "void GSCpuBackend::BeginTransfer(const GSTransferCommand &command)\n{\n    std::lock_guard<std::mutex> lock(m_mutex);")
    drakengard_replace_pinned(src "${anchor}" "#include \"gs_cpu_tiny_transfer.h\"\nvoid GSCpuBackend::BeginTransferImmediate(const GSTransferCommand &command)\n{\n    std::lock_guard<std::mutex> lock(m_mutex);\n${pub}" "retain original begin-transfer operation on the owning CPU backend")
    set(anchor "void GSCpuBackend::UploadImage(const uint8_t *data, uint32_t sizeBytes)\n{\n    std::lock_guard<std::mutex> lock(m_mutex);")
    drakengard_replace_pinned(src "${anchor}" "void GSCpuBackend::UploadImageImmediate(const uint8_t *data, uint32_t sizeBytes)\n{\n    std::lock_guard<std::mutex> lock(m_mutex);\n${pub}" "retain original image upload and texture-cache ordering")
    set(${variable} "${src}" PARENT_SCOPE)
endfunction()

function(drakengard_fifo_frontend variable)
    set(src "${${variable}}")
    drakengard_replace_pinned(src "    m_localMemoryStorage = vram;" "    std::lock_guard<std::recursive_mutex> state(m_stateMutex);\n    std::lock_guard lifetime(m_backendLifetimeMutex);\n    auto backing=drakengard::GsCpuDrawFifo::backingChange();\n    m_localMemoryStorage = vram;" "serialize frontend initialization with UI, replacement and backing lifetime")
    drakengard_replace_pinned(src "    m_backend->Initialize(vram, vramSize);\n    reset();" "    m_backend->Initialize(vram, vramSize);\n    if (auto* cpu=dynamic_cast<GSCpuBackend*>(m_backend.get())) cpu->BindCpuFrontend(this);\n    reset();" "identify true frontend for repeated runtime initialization")
    drakengard_replace_pinned(src [=[    std::lock_guard<std::mutex> backendLock(m_backendLifetimeMutex);
    if (m_backend)
    {
        m_backend->Flush();]=] [=[    std::lock_guard<std::mutex> backendLock(m_backendLifetimeMutex);
    auto backing=drakengard::GsCpuDrawFifo::backingChange();
    const bool oldReleased=drakengard::GsCpuDrawFifo::requiresRebind(this);
    if (oldReleased) { m_localMemoryStorage=nullptr; m_localMemorySize=0; }
    if (m_backend)
    {
        m_backend->Flush();]=] "do not pass a withdrawn allocation to a newly selected backend")
    drakengard_replace_pinned(src "    m_backend->Initialize(m_localMemoryStorage, m_localMemorySize);" "    m_backend->Initialize(m_localMemoryStorage, m_localMemorySize);\n    if (auto* cpu=dynamic_cast<GSCpuBackend*>(m_backend.get())) cpu->BindCpuFrontend(this,oldReleased);" "preserve withdrawn frontend lifetime until its actual GS::init")
    drakengard_replace_pinned(src "    m_backend = std::move(backend);\n    m_backend->Initialize("
        "    if (m_backend && drakengard::GsCpuDrawFifo::requested())\n        drakengard::gsFrameReplayCapture.detachVBlankBackend(m_backend.get());\n    m_backend = std::move(backend);\n    m_backend->Initialize(" "discard incomplete old capture on CPU backend replacement")
    drakengard_replace_pinned(src [=[    const GSTransferSnapshot transfer = m_backend ? m_backend->GetTransferSnapshot() : GSTransferSnapshot{};
    entry.trxdir = transfer.direction;]=] [=[    const auto* cpu = dynamic_cast<const GSCpuBackend*>(m_backend.get());
    const auto transfer = cpu ? cpu->HistoryAtIssue() : drakengard::GsFifoTransferView::from(
        m_backend ? m_backend->GetTransferSnapshot() : GSTransferSnapshot{});
    entry.trxdir = transfer.direction;]=] "history records actual CPU transfer fields without waiting for unrelated draws")
    drakengard_replace_pinned(src "    entry.transferPixels = m_backend ? m_backend->GetTransferSnapshot().totalPixels : 0u;"
        "    if (m_backend && !dynamic_cast<const GSCpuBackend*>(m_backend.get()))\n        entry.transferPixels = m_backend->GetTransferSnapshot().totalPixels;"
        "preserve foreign backend transfer query behavior")
    set(anchor "std::vector<GSDebugHistoryEntry> GS::getDebugHistory() const\n{\n    std::lock_guard<std::recursive_mutex> lock(m_stateMutex);")
    drakengard_replace_pinned(src "${anchor}" "${anchor}\n    if (drakengard::GsCpuDrawFifo::tinyRequested()) {\n        const auto order=drakengard::GsCpuDrawFifo::tinyOrder();\n        if (const auto* cpu=dynamic_cast<const GSCpuBackend*>(m_backend.get())) cpu->ConfirmTinyTransfers();\n    }" "publish ring entries only after their transfers have executed")
    foreach(fence IN ITEMS Signal Finish Label)
        set(anchor "        drakengard::gsFrameReplayCapture.guestFence(m_backend.get(), drakengard::GsDrawFence::${fence});")
        drakengard_replace_pinned(src "${anchor}" "        if (auto* cpu = dynamic_cast<GSCpuBackend*>(m_backend.get())) cpu->DrainCpuCommands(drakengard::Vif1FifoSite::${fence});\n${anchor}" "actual guest ${fence} after CPU draws")
    endforeach()
    foreach(anchor IN ITEMS "            if (command.direction == 1) drakengard::gsFrameReplayCapture.guestFence"
                            "    drakengard::gsFrameReplayCapture.guestFence(m_backend.get(), drakengard::GsDrawFence::Readback);")
        if(anchor MATCHES "command.direction")
            set(before "            if (command.direction == 1)\n                if (auto* cpu = dynamic_cast<GSCpuBackend*>(m_backend.get())) cpu->DrainCpuCommands(drakengard::Vif1FifoSite::Readback);")
        else()
            set(before "    if (auto* cpu = dynamic_cast<GSCpuBackend*>(m_backend.get())) cpu->DrainCpuCommands(drakengard::Vif1FifoSite::Readback);")
        endif()
        drakengard_replace_pinned(src "${anchor}" "${before}\n${anchor}" "guest readback follows queued draws")
    endforeach()
    drakengard_replace_pinned(src [=[            m_backend->Flush();
            m_backend->Sync(GSSyncReason::Presentation);
            auto completed = drakengard::gsFrameReplayCapture.vblankActive()
                ? drakengard::gsFrameReplayCapture.takeVBlank(m_backend.get()) : std::nullopt;]=] [=[            const bool exactCpu = drakengard::GsCpuDrawFifo::requested() &&
                drakengard::gsFrameReplayCapture.vblankActive() && dynamic_cast<GSCpuBackend*>(m_backend.get());
            auto completed = exactCpu ? drakengard::gsFrameReplayCapture.takeVBlank(m_backend.get()) : std::nullopt;
            if (!completed) {
                m_backend->Flush();
                m_backend->Sync(GSSyncReason::Presentation);
                if (drakengard::gsFrameReplayCapture.vblankActive())
                    completed = drakengard::gsFrameReplayCapture.takeVBlank(m_backend.get());
            }]=] "immutable completed CPU frame does not wait for subsequent draws")
    set(${variable} "${src}" PARENT_SCOPE)
endfunction()

function(drakengard_fifo_runtime variable)
    set(src "${${variable}}")
    drakengard_replace_pinned(src "    if (m_boundRdram == rdram && m_boundGSVram == gsVram)"
        "    if (m_boundRdram == rdram && m_boundGSVram == gsVram && !drakengard::GsCpuDrawFifo::memoryNeedsBind(&m_memory))" "an allocator may reuse both addresses after an actual PS2Memory lifetime change")
    drakengard_replace_pinned(src "    m_boundGSVram = gsVram;" "    m_boundGSVram = gsVram;\n    drakengard::GsCpuDrawFifo::memoryBound(&m_memory);" "only a successful core bind acknowledges new memory, independent of renderer changes")
    set(${variable} "${src}" PARENT_SCOPE)
endfunction()

function(drakengard_fifo_memory variable)
    set(src "${${variable}}")
    drakengard_replace_pinned(src "PS2Memory::~PS2Memory()\n{" "PS2Memory::~PS2Memory()\n{\n    drakengard::GsCpuDrawFifo::memoryBound(this);" "forget the memory owner's lifetime on destruction")
    drakengard_replace_pinned(src [=[    if (m_gsVRAM)
    {
        delete[] m_gsVRAM;]=] [=[    if (m_gsVRAM)
    {
        try { drakengard::GsCpuDrawFifo::beforeBackingRelease(m_gsVRAM); }
        catch (const std::exception& e) { std::fprintf(stderr,"[gs-cpu-worker] teardown: %s\n",e.what()); }
        catch (...) { std::fputs("[gs-cpu-worker] unknown failure during teardown\n",stderr); }
        delete[] m_gsVRAM;]=] "join raster writes before GS memory destruction")
    drakengard_replace_pinned(src "    auto cleanup = [this]()\n    {\n        delete[] m_rdram;"
        "    auto cleanup = [this]()\n    {\n        drakengard::GsCpuDrawFifo::beforeBackingRelease(m_gsVRAM,this);\n        delete[] m_rdram;" "fail before freeing any allocation when PS2 memory reinitialization observes a worker failure")
    set(${variable} "#include \"gs_cpu_draw_fifo.h\"\n${src}" PARENT_SCOPE)
endfunction()
