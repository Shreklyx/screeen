#include "exchange.h"

#include <utility>

namespace ss {

using files::Wire;

Exchange::Exchange(files::Setup setup, files::Tell tell) : setup_(std::move(setup)), tell_(std::move(tell)) {
  loop_.start(false);
  loop_.post([this] {
    keeper_.reset(new files::Keeper(loop_, tell_, setup_));
    asker_.reset(new files::Asker(loop_, tell_, setup_));
  });
}

Exchange::~Exchange() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    ports_.clear();
  }
  loop_.post([this] {
    asker_.reset();
    keeper_.reset();
    channels_.clear();
  });
  loop_.stop();
}

void Exchange::ask(const Json& request) {
  loop_.post([this, request] {
    asker_->ask(request);
    if (request["do"].str("") == "state") keeper_->tellApp();
  });
}

void Exchange::policy(const Json& p) {
  loop_.post([this, p] { keeper_->policy(files::Policy::from(p)); });
}

void Exchange::stop(const std::string& id) {
  loop_.post([this, id] { keeper_->stop(id); });
}

int Exchange::open(Wire::Out port, bool keeper, const std::string& peer, const std::string& name, bool allowed) {
  int channel;
  {
    std::lock_guard<std::mutex> lock(mu_);
    channel = ++last_;
    ports_[channel] = std::move(port);
  }
  loop_.post([=] {
    // (the port is asked for each time: the session may be over by then)
    auto with = [this](int c, const std::function<void(Wire::Out&)>& fn) {
      std::lock_guard<std::mutex> lock(mu_);
      auto it = ports_.find(c);
      if (it != ports_.end()) fn(it->second);
    };
    Wire::Out out;
    out.write = [with](int c, Bulk::Stream s, Bytes r) { with(c, [&](Wire::Out& p) { p.write(c, s, std::move(r)); }); };
    out.askRoom = [with](int c, size_t below) { with(c, [&](Wire::Out& p) { p.askRoom(c, below); }); };
    out.release = [with](int c, size_t n) { with(c, [&](Wire::Out& p) { p.release(c, n); }); };
    Channel& c = channels_[channel];
    c.keeper = keeper;
    c.wire.reset(new Wire(loop_, out, channel));
    c.wire->take = [this, channel, keeper](const Bytes& record) {
      if (keeper) keeper_->came(channel, record);
      else asker_->came(channel, record);
    };
    if (keeper) keeper_->opened(*c.wire, peer, name, allowed);
    else asker_->opened(*c.wire, peer);
  });
  return channel;
}

void Exchange::allowed(int channel, bool yes) {
  loop_.post([=] { keeper_->allowed(channel, yes); });
}

void Exchange::record(int channel, Bulk::Stream stream, Bytes record) {
  loop_.post([this, channel, stream, record = std::move(record)]() mutable {
    auto it = channels_.find(channel);
    if (it == channels_.end()) return;
    if (stream == Bulk::Data) return it->second.wire->came(std::move(record));
    const Json m = Json::parse(std::string(record.begin(), record.end()));
    if (!m.isObject()) return;
    if (it->second.keeper) keeper_->said(channel, m);
    else asker_->said(channel, m);
  });
}

void Exchange::room(int channel, uint64_t gone) {
  loop_.post([=] {
    auto it = channels_.find(channel);
    if (it != channels_.end()) it->second.wire->room(gone);
  });
}

void Exchange::close(int channel) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (!ports_.erase(channel)) return;
  }
  loop_.post([=] {
    auto it = channels_.find(channel);
    if (it == channels_.end()) return;
    it->second.wire->takeRest();
    if (it->second.keeper) keeper_->closed(channel);
    else asker_->closed(channel);
    channels_.erase(it);
  });
}

void Exchange::tooOld(const std::string& host) {
  loop_.post([this, host] { tell_(Json::object().set("type", "files").set("what", "there").set("host", host).set("files", false).set("why", "old")); });
}

}  // namespace ss
