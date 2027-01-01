#include "exchange.h"

#include <utility>

namespace ss {

using files::Wire;

Exchange::Exchange(files::Setup setup, files::Tell tell, clip::Setup clip, power::Setup power) : setup_(std::move(setup)), tell_(std::move(tell)) {
  clip::Clip::Rest rest;
  rest.readable = [this](int c, const std::string& path) { return keeper_->readable(c, path); };
  rest.writable = [this](int c, const std::string& path, files::Where& at) { return keeper_->writable(c, path, at); };
  rest.put = [this](const std::string& host, const std::vector<std::string>& from, const files::Where& to) {
    Json all = Json::array();
    for (const std::string& path : from) all.push(path);
    asker_->ask(Json::object().set("do", "put").set("ask", "clip").set("host", host).set("from", all).set("place", to.place).set("way", files::wayOf(to.way)));
  };
  rest.get = [this](const std::string& host, const Json& names, const std::string& place, const Json& way, const std::string& to) {
    asker_->ask(Json::object().set("do", "get").set("ask", "paste").set("host", host).set("names", names).set("place", place).set("way", way).set("to", to));
  };
  rest.drop = [this](const std::string& id) {
    for (const char* what : {"cancel", "forget"}) asker_->ask(Json::object().set("do", what).set("id", id));
  };
  rest.pasted = [this](int c, uint32_t p, bool go, const std::string& why) {
    std::lock_guard<std::mutex> lock(mu_);
    const auto it = ports_.find(c);
    if (it != ports_.end() && it->second.pasted) it->second.pasted(c, p, go, why);
  };
  if (setup_.asks) clip.folder = setup_.notes;
  clip_.reset(new clip::Clip(loop_, tell_, std::move(clip), std::move(rest)));
  power.folder = setup_.notes, power.os = setup_.os, power.name = setup_.name, power.asks = setup_.asks;
  loop_.start(false);
  loop_.post([this, power = std::move(power)] {
    power_.reset(new power::Power(loop_, tell_, power));
    keeper_.reset(new files::Keeper(loop_, tell_, setup_));
    asker_.reset(new files::Asker(loop_, [this](const Json& e) {
      tell_(e);
      clip_->told(e);
    }, setup_));
  });
}

Exchange::~Exchange() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    ports_.clear();
  }
  loop_.post([this] {
    power_.reset();
    clip_.reset();
    asker_.reset();
    keeper_.reset();
    channels_.clear();
  });
  loop_.stop();
}

void Exchange::ask(const Json& request) {
  loop_.post([this, request] {
    if (request["do"].str("") == "clip") return clip_->ask(request);
    if (request["do"].str("") == "power") return power_->ask(request);
    asker_->ask(request);
    if (request["do"].str("") == "state") keeper_->tellApp(), clip_->ask(Json::object()), power_->ask(Json::object());
  });
}

void Exchange::policy(const Json& p) {
  loop_.post([this, p] {
    keeper_->policy(files::Policy::from(p));
    clip_->share(p["clipboard"].b(false));
  });
}

void Exchange::stop(const std::string& id) {
  loop_.post([this, id] { keeper_->stop(id); });
}

int Exchange::open(Wire::Out port, bool keeper, const std::string& peer, const std::string& name, bool allowed, bool control) {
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
      if (clip::Clip::mine(record)) clip_->came(channel, record);
      else if (keeper) keeper_->came(channel, record);
      else asker_->came(channel, record);
    };
    if (keeper) keeper_->opened(*c.wire, peer, name, allowed);
    else asker_->opened(*c.wire, peer);
    clip_->opened(*c.wire, keeper, peer, name);
    power_->opened(*c.wire, keeper, peer, name, allowed && control);
  });
  return channel;
}

void Exchange::allowed(int channel, bool yes, bool control) {
  loop_.post([=] {
    keeper_->allowed(channel, yes);
    power_->allowed(channel, yes && control);
  });
}

void Exchange::record(int channel, Bulk::Stream stream, Bytes record) {
  loop_.post([this, channel, stream, record = std::move(record)]() mutable {
    auto it = channels_.find(channel);
    if (it == channels_.end()) return;
    if (stream == Bulk::Data) return it->second.wire->came(std::move(record));
    const Json m = Json::parse(std::string(record.begin(), record.end()));
    if (!m.isObject()) return;
    if (m.has("clip")) clip_->said(channel, m);
    else if (m.has("power")) power_->said(channel, m);
    else if (it->second.keeper) keeper_->said(channel, m);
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
    power_->closed(channel);
    clip_->closed(channel);
    if (it->second.keeper) keeper_->closed(channel);
    else asker_->closed(channel);
    channels_.erase(it);
  });
}

void Exchange::controls(int channel, bool yes) {
  loop_.post([=] { clip_->controls(channel, yes); });
}

void Exchange::driving(int channel, bool yes) {
  loop_.post([=] { clip_->driving(channel, yes); });
}

void Exchange::paste(int channel, uint32_t p, bool plain) { clip_->paste(channel, p, plain); }

void Exchange::pasteOver(int channel, uint32_t p) {
  loop_.post([=] { clip_->pasteOver(channel, p); });
}

void Exchange::picture(int channel) {
  loop_.post([=] { power_->picture(channel); });
}

void Exchange::locked(bool yes) {
  loop_.post([=] { power_->locked(yes); });
}

void Exchange::noPassage(const std::string& host, bool old) {
  loop_.post([this, host, why = old ? "old" : "service"] {
    tell_(Json::object().set("type", "files").set("what", "there").set("host", host).set("files", false).set("why", why));
    power_->noPassage(host, why);
  });
}

}  // namespace ss
