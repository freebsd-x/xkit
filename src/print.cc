#include "xkit/print.h"
#include "shared/protocol.h"
#include "shared/personal_data.h"
#include "xkit/application.h"
#include "xkit/file_dialog.h"
#include "xkit/toast.h"
#include "xkit/translator.h"
#include "xkit/xbus_client.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <sys/mman.h>
#include <unistd.h>

namespace fbx::xkit {

namespace {

bool g_asking = false;

void failed(const std::string& why) { (void)Toast::show(trf("Couldn't print: {0}", {tr(why)}), 5000); }

bool writeAll(int fd, const std::string& bytes) {
    for (size_t done = 0; done < bytes.size();) {
        const ssize_t n = ::pwrite(fd, bytes.data() + done, bytes.size() - done, static_cast<off_t>(done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        done += static_cast<size_t>(n);
    }
    return true;
}

// "report.txt" is saved as "report.pdf".
std::string pdfName(std::string title) {
    const size_t dot = title.rfind('.');
    if (dot != std::string::npos && dot > 0 && title.size() - dot <= 6 && title.find(' ', dot) == std::string::npos) title.resize(dot);
    for (char& c : title) if (c == '/') c = '-';
    while (title.size() > 100) {                 // (whole characters, and what the request holds)
        while ((title.back() & 0xC0) == 0x80) title.pop_back();
        title.pop_back();
    }
    if (title.empty() || title.front() == '.') title = "Document";
    return title + ".pdf";
}

void save(XBusClient& bus, const std::string& title, std::shared_ptr<const std::string> pdf) {
    XFileDialog::pickToSave(bus, "Save as PDF", pdfName(title), [pdf](XFileDialog::Picked p) {
        if (p.cancelled) return;
        if (!p.fd) { (void)Toast::show(trf("Couldn't save the PDF: {0}", {tr(p.error)}), 5000); return; }
        // (A longer file that was there before is cut only once the new one is in place.)
        if (!writeAll(p.fd.get(), *pdf) || ::ftruncate(p.fd.get(), static_cast<off_t>(pdf->size())) != 0) {
            (void)Toast::show(trf("Couldn't save the PDF: {0}", {std::strerror(errno)}), 5000);
            return;
        }
        (void)Toast::show(trf("Saved {0}", {p.path.substr(p.path.rfind('/') + 1)}));
    });
}

void submit(XBusClient& bus, uint32_t ticket, const std::string& pdf) {
    xserver::UniqueFd fd(::shm_open(SHM_ANON, O_RDWR | O_CLOEXEC, 0600));
    if (!fd || ::ftruncate(fd.get(), static_cast<off_t>(pdf.size())) != 0 || !writeAll(fd.get(), pdf)) {
        failed("there isn't enough memory");
        return;
    }
    shared::PrintSubmit req{ticket};
    // (How it went is the desktop's to say, in a notification.)
    bus.Call("com.freebsdx.Print", static_cast<uint32_t>(shared::PrintSpoolerOpcode::Submit),
             {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr, std::move(fd));
}

}  // namespace

bool Print::isShortcut(int type, int code, int pressed, int modifiers) noexcept {
    return type == static_cast<int>(shared::InputEventType::KeyPress) && code == 25 && pressed != 0 &&
           (modifiers & 0xF) == 2;
}

void Print::document(const std::string& title, Document document, Make make) {
    auto* bus = XApplication::getBus();
    if (!bus || !make || g_asking) return;
    shared::PrintAsk ask{};
    shared::personal::put(ask.title_, title);
    ask.pages_ = document.pages > 0 ? static_cast<uint32_t>(document.pages) : 0;
    ask.own_pages_ = document.own_pages ? 1 : 0;
    g_asking = true;
    bus->Call("com.freebsdx.Print", static_cast<uint32_t>(shared::PrintSpoolerOpcode::Ask),
              {reinterpret_cast<const uint8_t*>(&ask), sizeof(ask)},
              [bus, title, make = std::move(make)](const shared::XBusMessage& m) {
                  g_asking = false;
                  shared::PrintChoice c{};
                  std::memcpy(&c, m.payload_, sizeof(c));
                  c.error_[sizeof(c.error_) - 1] = '\0';
                  if (c.print_ == 0) {
                      if (c.error_[0]) failed(c.error_);
                      return;
                  }
                  Job job;
                  job.paper = c.paper_ <= 3 ? static_cast<Paper>(c.paper_) : Paper::A4;
                  job.range = {static_cast<int>(c.from_), static_cast<int>(c.to_)};
                  job.save = c.save_ != 0;
                  std::string error;
                  auto pdf = std::make_shared<const std::string>(make(job, error));
                  if (pdf->empty()) failed(error.empty() ? "the pages couldn't be made" : error);
                  else if (job.save) save(*bus, title, pdf);
                  else submit(*bus, c.ticket_, *pdf);
              });
}

}  // namespace fbx::xkit
