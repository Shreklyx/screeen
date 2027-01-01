#include "starts.h"

namespace ss::ui {

Starts::Starts(Setup s) : setup_(std::move(s)) {
  power::Links::Setup l;
  l.open = setup_.connect;
  l.ask = setup_.ask;
  l.changed = [this](const std::string& computer) { show(computer); };
  links_ = std::make_unique<power::Links>(std::move(l));
  setup_.ask(Json::object().set("do", "power")); // (what is known of them from before)
}

Starts::~Starts() {
  for (const auto& w : std::exchange(open_, {})) w.second->close();
}

/** It is one of the account's others. */
std::unique_ptr<home::Computer> Starts::known(const std::string& computer) const {
  for (home::Computer& c : setup_.computers())
    if (c.id == computer && !c.own) return std::make_unique<home::Computer>(std::move(c));
  return nullptr;
}

void Starts::open(const std::string& which) {
  const std::string computer = which; // (a copy: it may come from what changes below)
  const bool here = computer.empty();
  if (!here && !known(computer)) return;
  std::shared_ptr<StartScreen> w = windowOf(computer);
  if (!w) {
    w = setup_.window([this, computer](const std::string& what, bool attended) { asked(computer, what, attended); }, [this, computer] { closed(computer); });
    if (!w) return;
    open_[computer] = w;
    if (!here) links_->look(computer, true);
  }
  if (here && !looking_) {
    const Json kept = setup_.kept(); // (its background program may have looked since)
    if (kept["report"].isObject() && kept["report"]["facts"]["at"].num(0) >= here_["report"]["facts"]["at"].num(0)) here_ = kept;
  }
  show(computer);
  w->front();
  if (here && !here_["report"].isObject()) look();
}

void Starts::settle(const Json& account, const std::string& connected) {
  std::set<std::string> taken;
  if (!connected.empty()) taken.insert(connected);
  links_->account(account, std::move(taken));
  for (const auto& w : std::map<std::string, std::shared_ptr<StartScreen>>(open_)) { // (a copy: one that goes is taken out)
    if (w.first.empty()) continue;
    if (known(w.first)) {
      show(w.first);
    } else {
      closed(w.first);
      w.second->close();
    }
  }
}

void Starts::told(const Json& of) {
  const std::string computer = of["host"].str("");
  if (computer.empty()) return;
  told_[computer] = of;
  links_->told(of);
  show(computer);
}

void Starts::looked(const Json& of) {
  looking_ = false;
  if (of["report"].isObject()) here_ = of;
  show("");
}

std::shared_ptr<StartScreen> Starts::windowOf(const std::string& computer) const {
  const auto w = open_.find(computer);
  return w == open_.end() ? nullptr : w->second;
}

void Starts::show(const std::string& computer) {
  const std::shared_ptr<StartScreen> w = windowOf(computer);
  if (!w) return;
  if (computer.empty()) return w->show(Json::object().set("local", true).set("checking", looking_).set("report", here_["report"]), setup_.here, true);
  const std::unique_ptr<home::Computer> c = known(computer);
  if (!c) return;
  const auto told = told_.find(computer);
  Json of = told == told_.end() ? Json::object() : told->second;
  if (const std::string says = links_->says(computer); !says.empty()) of.set("says", says);
  w->show(of, c->name, links_->online(computer));
}

void Starts::look() {
  if (std::exchange(looking_, true)) return;
  show("");
  setup_.look();
}

/** A press in its window. (By value: what is pressed may close it.) */
void Starts::asked(std::string computer, std::string what, bool attended) {
  if (computer.empty()) return what == "check" ? look() : void();
  if (what == "wake") return links_->wake(computer);
  if (what == "open") return setup_.desktop(computer);
  Json r = Json::object().set("do", "power").set("host", computer);
  if (what == "check" || what == "done") r.set(what, true);
  else if (what == "restart") r.set("restart", "windows");
  else if (what == "firmware") r.set("restart", "firmware").set("near", attended);
  else return;
  setup_.ask(r);
}

void Starts::closed(std::string computer) {
  open_.erase(computer);
  if (!computer.empty()) links_->look(computer, false);
}

}  // namespace ss::ui
