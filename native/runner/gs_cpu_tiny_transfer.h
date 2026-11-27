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

void GSCpuBackend::ConfirmTinyResult(uint32_t direction,uint32_t pixels) const
{
    const auto actual=m_historyTransfer.load(std::memory_order_relaxed);
    if (actual.direction!=direction || actual.totalPixels!=pixels)
        throw std::logic_error("CPU transfer did not reach its queued history state");
}

void GSCpuBackend::BeginTransfer(const GSTransferCommand& command)
{
    const auto order=drakengard::GsCpuDrawFifo::tinyOrder();
    if (order.owns_lock()) {
        m_tinyExpectingImage=false;
        uint64_t ticket{};
        if (drakengard::gsCpuFifoSession.tinyTransfers && command.direction==0 &&
            command.bitbltbuf.dpsm==GS_PSM_CT32 && command.trxreg.rrw==8 && command.trxreg.rrh==2 &&
            CanQueueCpuCommand() && m_drawFifo.submit(this,ExecuteCpuCommand,drakengard::GsFifoTinyBegin{command},&ticket)) {
            m_tinyExpectingImage=true;
            PublishTransferAtIssue(ticket,{0,16});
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
        const bool whole=std::exchange(m_tinyExpectingImage,false);
        if (whole && drakengard::gsCpuFifoSession.tinyTransfers && data && sizeBytes==64 && CanQueueCpuCommand() &&
            m_vram && !drakengard::gsTransferSourceAliases(data,sizeBytes,m_vram,m_vramSize)) {
            drakengard::GsFifoTinyUpload upload;
            std::memcpy(upload.bytes.data(),data,upload.bytes.size());
            uint64_t ticket{};
            if (m_drawFifo.submit(this,ExecuteCpuCommand,upload,&ticket)) {
                PublishTransferAtIssue(ticket,{3,0});
                return;
            }
        }
    }
    // A source in GS memory may be written by an earlier draw. Consume its
    // bytes only after that draw, through the original synchronous operation.
    DrainCpuCommands(drakengard::Vif1FifoSite::Upload);
    UploadImageImmediate(data,sizeBytes);
    if (order.owns_lock()) PublishTransferAtIssue(0,m_historyTransfer.load(std::memory_order_relaxed));
}
