// Included by the generated CPU backend, next to the original transfer methods.
// The worker uses those methods for all cursor, VRAM and texture-cache effects.
drakengard::GsFifoTransferView GSCpuBackend::HistoryAtIssue() const noexcept
{
    return drakengard::GsCpuDrawFifo::tinyRequested()
        ? m_issuedTransferView.load(std::memory_order_acquire)
        : m_historyTransfer.load(std::memory_order_relaxed);
}

void GSCpuBackend::PublishTransferAtIssue(uint64_t ticket,drakengard::GsFifoTransferView view)
{
    m_issuedTransferView.store(view,std::memory_order_release);
    m_lastTinyTicket.store(ticket,std::memory_order_release);
}

void GSCpuBackend::ConfirmTinyTransfers() const
{
    const uint64_t ticket=m_lastTinyTicket.load(std::memory_order_acquire);
    if (ticket && ticket>m_confirmedTinyTicket) {
        m_drawFifo.drain(drakengard::Vif1FifoSite::PublicTransfer,ticket);
        m_confirmedTinyTicket=ticket;
    }
}

drakengard::GsFifoTransferView GSCpuBackend::GetHistoryTransfer() const
{
    const auto order=drakengard::GsCpuDrawFifo::tinyOrder();
    if (order.owns_lock()) ConfirmTinyTransfers();
    return m_historyTransfer.load(std::memory_order_relaxed);
}

namespace {
inline bool gsSupportedQueuedUploadDpsm(uint8_t dpsm) noexcept {
    switch (dpsm) {
    case GS_PSM_CT32:
    case GS_PSM_Z32:
    case GS_PSM_CT24:
    case GS_PSM_Z24:
    case GS_PSM_CT16:
    case GS_PSM_CT16S:
    case GS_PSM_Z16:
    case GS_PSM_Z16S:
    case GS_PSM_T8:
    case GS_PSM_T8H:
    case GS_PSM_T4:
    case GS_PSM_T4HL:
    case GS_PSM_T4HH:
        return true;
    default:
        return false;
    }
}

inline bool gsAdvanceQueuedUploadPixels(uint8_t dpsm, uint32_t sizeBytes, uint32_t totalPixels,
                                        uint32_t copiedPixels, uint32_t& outCopied) noexcept {
    if (totalPixels == 0u || copiedPixels >= totalPixels) return false;
    uint64_t advance = 0u;
    switch (dpsm) {
    case GS_PSM_CT32:
    case GS_PSM_Z32:
        if ((sizeBytes % 4u) != 0u) return false;
        advance = sizeBytes / 4u;
        break;
    case GS_PSM_CT24:
    case GS_PSM_Z24:
        if ((sizeBytes % 3u) != 0u) return false;
        advance = sizeBytes / 3u;
        break;
    case GS_PSM_CT16:
    case GS_PSM_CT16S:
    case GS_PSM_Z16:
    case GS_PSM_Z16S:
        if ((sizeBytes % 2u) != 0u) return false;
        advance = sizeBytes / 2u;
        break;
    case GS_PSM_T8:
    case GS_PSM_T8H:
        advance = sizeBytes;
        break;
    case GS_PSM_T4:
    case GS_PSM_T4HL:
    case GS_PSM_T4HH:
        advance = std::min<uint64_t>(totalPixels - copiedPixels, uint64_t(sizeBytes) * 2u);
        break;
    default:
        return false;
    }
    outCopied = static_cast<uint32_t>(std::min<uint64_t>(totalPixels, uint64_t(copiedPixels) + advance));
    return true;
}
}

void GSCpuBackend::ConfirmTinyResult(uint32_t direction,uint32_t pixels) const
{
    const auto expected=m_drawFifo.currentExpectedTransfer({direction,pixels});
    const auto actual=m_historyTransfer.load(std::memory_order_relaxed);
    if (actual.direction!=expected.direction || actual.totalPixels!=expected.totalPixels)
        throw std::logic_error("CPU transfer did not reach its queued history state");
}

void GSCpuBackend::BeginTransfer(const GSTransferCommand& command)
{
    const auto order=drakengard::GsCpuDrawFifo::tinyOrder();
    if (order.owns_lock()) {
        m_tinyExpectingImage=false;
        const uint32_t totalPixels=static_cast<uint32_t>(command.trxreg.rrw)*static_cast<uint32_t>(command.trxreg.rrh);
        uint64_t ticket{};
        if (drakengard::gsCpuFifoSession.tinyTransfers && command.direction==0u &&
            totalPixels>0u && gsSupportedQueuedUploadDpsm(command.bitbltbuf.dpsm) &&
            CanQueueCpuCommand() &&
            m_drawFifo.submit(this,ExecuteCpuCommand,drakengard::GsFifoTinyBegin{command,{0u,totalPixels}},&ticket)) {
            m_tinyExpectingImage=true;
            drakengard::gsCpuFifoSession.hostTransferDpsm=command.bitbltbuf.dpsm;
            drakengard::gsCpuFifoSession.hostTransferTotalPixels=totalPixels;
            drakengard::gsCpuFifoSession.hostTransferCopiedPixels=0u;
            PublishTransferAtIssue(ticket,{0u,totalPixels});
            return;
        }
    }
    DrainCpuCommands(drakengard::gsTransferWaitSite(command.direction));
    BeginTransferImmediate(command);
    if (order.owns_lock()) PublishTransferAtIssue(0,m_historyTransfer.load(std::memory_order_relaxed));
}

void GSCpuBackend::UploadImage(const uint8_t* data,uint32_t sizeBytes)
{
    const auto order=drakengard::GsCpuDrawFifo::tinyOrder();
    if (order.owns_lock()) {
        constexpr uint32_t kMaxQueuedUploadBytes=1024u*1024u;
        uint32_t nextCopied=0u;
        if (m_tinyExpectingImage && drakengard::gsCpuFifoSession.tinyTransfers && data &&
            sizeBytes>0u && sizeBytes<=kMaxQueuedUploadBytes && CanQueueCpuCommand() &&
            m_vram && !drakengard::gsTransferSourceAliases(data,sizeBytes,m_vram,m_vramSize) &&
            gsAdvanceQueuedUploadPixels(drakengard::gsCpuFifoSession.hostTransferDpsm,sizeBytes,
                                        drakengard::gsCpuFifoSession.hostTransferTotalPixels,
                                        drakengard::gsCpuFifoSession.hostTransferCopiedPixels,nextCopied)) {
            const bool finished=nextCopied>=drakengard::gsCpuFifoSession.hostTransferTotalPixels;
            const drakengard::GsFifoTransferView nextView=finished
                ? drakengard::GsFifoTransferView{3u,0u}
                : drakengard::GsFifoTransferView{0u,drakengard::gsCpuFifoSession.hostTransferTotalPixels};
            uint64_t ticket{};
            if (m_drawFifo.submitUpload(this,ExecuteCpuCommand,{data,sizeBytes},nextView,&ticket)) {
                drakengard::gsCpuFifoSession.hostTransferCopiedPixels=nextCopied;
                m_tinyExpectingImage=!finished;
                PublishTransferAtIssue(ticket,nextView);
                return;
            }
        }
        m_tinyExpectingImage=false;
    }
    // A source in GS memory may be written by an earlier draw. Consume its
    // bytes only after that draw, through the original synchronous operation.
    DrainCpuCommands(drakengard::Vif1FifoSite::Upload);
    UploadImageImmediate(data,sizeBytes);
    if (order.owns_lock()) PublishTransferAtIssue(0,m_historyTransfer.load(std::memory_order_relaxed));
}
