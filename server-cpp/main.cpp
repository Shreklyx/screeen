#include "server.h"
#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include <array>
#include <iostream>

namespace sc {
namespace net=boost::asio;
namespace beast=boost::beast;
namespace http=beast::http;
namespace ws=beast::websocket;
using tcp=net::ip::tcp;
using udp=net::ip::udp;
using Task=net::awaitable<void>;
using net::use_awaitable;

struct File { std::string type, body, etag; };
struct Server {
  net::io_context& io;
  Config cfg;
  Relay relay;
  Rooms rooms;
  Budget budget;
  std::map<std::string,File> files;
  tcp::acceptor listener;
  udp::socket datagrams;
  std::set<Wire*> clients;
  net::steady_timer sweepTimer;
  bool stopping=false;
  void stop() {
    stopping=true;
    boost::system::error_code ec;
    listener.close(ec);
    datagrams.close(ec);
    sweepTimer.cancel();
    for (auto wire:clients) wire->end();
  }
  Server(net::io_context& io,Config cfg):io(io),cfg(std::move(cfg)),rooms(this->cfg,relay),listener(io),datagrams(io),sweepTimer(io) {
    auto add=[&](std::string name,std::string type) {
      auto body=readFile(this->cfg.publicDir/name,8<<20);
      auto tag="\""+b64(hash(body,true),true).substr(0,16)+"\"";
      files.emplace("/"+name,File{type,std::move(body),tag});
    };
    add("index.html","text/html; charset=utf-8");
    add("zeylu.svg","image/svg+xml");
    add("favicon.svg","image/svg+xml");
    add("style.css","text/css; charset=utf-8");
    add("manifest.webmanifest","application/manifest+json; charset=utf-8");
    add("ss-web.wasm","application/wasm");
    for (auto f:{"app.js","account.js","pixel-lossless.js","pixel-worker.js","direct-audio.js","direct-web.js","bulk.js","power-words.js","power.js","exchange.js","power-view.js","sound-state.js","capture-audio.js","room-key.js","remote-control.js","touch-control.js","ss-web.js"})
      add(f,"text/javascript; charset=utf-8");
    for (auto f:{"apple-touch-icon.png","icon-192.png","icon-512.png","icon-maskable-512.png"}) add(f,"image/png");
    auto addr=net::ip::make_address(this->cfg.host);
    listener.open(addr.is_v4()?tcp::v4():tcp::v6());
    listener.set_option(tcp::acceptor::reuse_address(true));
    listener.bind({addr,uint16_t(this->cfg.port)});
    listener.listen();
    if (this->cfg.directPort) {
      datagrams.open(udp::v4());
      datagrams.bind({addr.to_v4(),uint16_t(this->cfg.directPort)});
      datagrams.non_blocking(true);
    }
  }
  Task accept();
  Task udpLoop() {
    std::array<char,65536> buf;
    while (true) {
      udp::endpoint ep;
      auto n=co_await datagrams.async_receive_from(net::buffer(buf),ep,use_awaitable);
      std::string_view packet(buf.data(),n);
      std::string ack;
      Address dest;
      if (!relay.datagram(packet,{ep.address().to_v4().to_uint(),ep.port()},dest,ack)) continue;
      boost::system::error_code ec;
      datagrams.send_to(net::buffer(packet),{net::ip::address_v4(dest.ip),dest.port},0,ec);
      if (ec) ++relay.dropped;
      else if (ack.empty()) relay.forwarded+=n;
    }
  }
  Task sweep() {

    for (unsigned tick=1;;tick++) {
      sweepTimer.expires_after(1s);
      co_await sweepTimer.async_wait(use_awaitable);
      rooms.expireInvites(); // (an invitation ends on time)
      if (tick%15) continue;
      rooms.sweep(Clock::now());
      relay.sweep(Clock::now());
    }
  }
};

Packet Budget::make() {
  return Packet(new std::string,[this](auto* s) {
    used-=s->size();
    delete s;
  });
}
bool Budget::append(Packet& s,const char* data,size_t n) {
  if (n>limit-used) return false;
  s->append(data,n);
  used+=n;
  return true;
}
static std::string trim(std::string s) {
  auto begin=s.find_first_not_of(" \t");
  if (begin==s.npos) return {};
  return s.substr(begin,s.find_last_not_of(" \t")-begin+1);
}
struct Connection:Wire,std::enable_shared_from_this<Connection> {
  Server& server;
  ws::stream<beast::tcp_stream> socket;
  struct Output { Packet bytes; bool binary; Time time; };
  std::deque<Output> queue;
  size_t pending=0;
  bool ended=false;
  Connection(Server& s,tcp::socket fd):server(s),socket(std::move(fd)) {}

  void end() override {
    if (ended) return;
    ended=true;
    boost::system::error_code ec;
    beast::get_lowest_layer(socket).socket().close(ec);
  }
  // text (signaling): a small queue; binary (the direct path's packets): what Relay::packet let through, up to
  // its limit – it decides what is late (see buffered, waited)
  bool send(Packet data,bool binary) override {
    if (ended || (binary ? pending>(32u<<20) || queue.size()>=8192 : pending>=(1u<<20) || queue.size()>=256)) return false;
    const size_t limit=binary ? (32u<<20) : (1u<<20);
    if (data->size()>limit || pending>limit-data->size()) return false;
    bool start=queue.empty();
    pending+=data->size();
    queue.push_back({std::move(data),binary,Clock::now()});
    if (start) {
      auto self=shared_from_this();
      net::co_spawn(server.io,writeLoop(),[self](std::exception_ptr err){if (err) self->end();});
    }
    return true;
  }
  size_t buffered() const override { return pending; }
  Clock::duration waited() const override { return queue.empty() ? Clock::duration{} : Clock::now()-queue.front().time; }
  Task writeLoop() {
    while (!ended && !queue.empty()) {
      auto& front=queue.front();
      socket.binary(front.binary);
      co_await socket.async_write(net::buffer(*front.bytes),use_awaitable);
      pending-=front.bytes->size();
      queue.pop_front();
    }
  }
  Task httpReply(http::request<http::empty_body>& req,std::string path,bool forbidden) {
    http::response<http::string_body> reply{http::status::ok,req.version()};
    reply.keep_alive(req.keep_alive() && !forbidden);
    auto host=std::string(req[http::field::host]);
    std::erase_if(host,[](unsigned char c){return !isalnum(c) && std::string_view(".:[]-").find(c)==std::string_view::npos;});
    reply.set("Content-Security-Policy","default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; style-src 'self'; img-src 'self' data:; connect-src 'self' wss://"+host+" ws://"+host+"; media-src 'self' blob:; base-uri 'none'; form-action 'self'; frame-ancestors 'none'");
    reply.set("Permissions-Policy","display-capture=(self), microphone=(self), camera=(), geolocation=()");
    reply.set("X-Content-Type-Options","nosniff");
    reply.set("X-Frame-Options","DENY");
    reply.set("Referrer-Policy","no-referrer");
    reply.set(http::field::content_type,"text/plain; charset=utf-8");
    reply.set(http::field::cache_control,"no-store");
    if (path=="/") path="/index.html";
    if (path=="/apple-touch-icon-precomposed.png") path="/apple-touch-icon.png";
    auto file=server.files.find(path);
    if (forbidden) reply.result(http::status::forbidden);
    else if (req.method()!=http::verb::get && req.method()!=http::verb::head) {
      reply.result(http::status::method_not_allowed);
      reply.set(http::field::allow,"GET, HEAD");
      reply.body()="Method not allowed";
    } else if (path=="/healthz" || path=="/readyz") reply.body()="ok";
    else if (path=="/metrics") {
      reply.body()="screeen_relay_sessions "+std::to_string(server.relay.sessions.size())+
        "\nscreeen_relay_forwarded_bytes_total "+std::to_string(server.relay.forwarded)+
        "\nscreeen_relay_dropped_packets_total "+std::to_string(server.relay.dropped)+
        "\nscreeen_connections "+std::to_string(server.clients.size())+
        "\nscreeen_buffered_bytes "+std::to_string(server.budget.used)+"\n";
    } else if (file==server.files.end()) {
      reply.result(http::status::not_found);
      reply.body()="Nincs ilyen oldal";
    } else {
      auto& f=file->second;
      reply.set(http::field::content_type,f.type);
      reply.set(http::field::cache_control,"no-cache");
      reply.set(http::field::etag,f.etag);
      if (req[http::field::if_none_match]==f.etag) reply.result(http::status::not_modified);
      else if (req.method()==http::verb::head) reply.content_length(f.body.size());
      else reply.body()=f.body;
    }
    if (req.method()==http::verb::head) {
      if (!reply.body().empty()) reply.content_length(reply.body().size());
      reply.body().clear();
    } else if (reply.result()!=http::status::not_modified) reply.prepare_payload();
    co_await http::async_write(socket.next_layer(),reply,use_awaitable);
  }
  Task run() {
    auto& transport=socket.next_layer();
    ip=transport.socket().remote_endpoint().address().to_string();
    beast::flat_buffer buffer(16<<10);
    bool direct=false;
    http::request<http::empty_body> req;
    std::string path; // (after the loop too: the upgrade's origin check answers with it)
    for (;;) {
    transport.expires_after(10s);
    http::request_parser<http::empty_body> parser;
    parser.header_limit(8<<10);
    parser.body_limit(0);
    co_await http::async_read(transport,buffer,parser,use_awaitable);
    req=parser.release();
    path=std::string(req.target());
    path=path.substr(0,path.find('?'));
    direct=path=="/direct";
    if (!ws::is_upgrade(req) || (!direct && path!="/ws")) {
      co_await httpReply(req,path,false);
      if (!req.keep_alive()) co_return;
      continue;
    }
    break;
    }
    auto origin=std::string(req[http::field::origin]);
    auto host=std::string(req[http::field::host]);
    if (!origin.empty() && origin!="http://"+host && origin!="https://"+host) {
      co_await httpReply(req,path,true);
      co_return;
    }
    this->origin=origin; // (a page's: passkeys are made for it – accounts.cpp)
    if (server.cfg.trustProxy) {
      auto xff=std::string(req["X-Forwarded-For"]);
      auto candidate=trim(xff.substr(xff.rfind(',')+1));
      boost::system::error_code ec;
      auto forwarded=net::ip::make_address(candidate,ec);
      if (!ec) ip=forwarded.to_string();
    }
    transport.expires_never();
    auto timeout=ws::stream_base::timeout::suggested(beast::role_type::server);
    timeout.idle_timeout=60s;
    timeout.keep_alive_pings=true;
    socket.set_option(timeout);
    socket.read_message_max((64<<10)+256); // (the direct path's parts: 64 KiB + their header; server/direct-relay.js)
    co_await socket.async_accept(req,use_awaitable);
    bool authorized=false;
    net::steady_timer deadline(server.io);
    if (direct) {
      deadline.expires_after(10s);
      deadline.async_wait([weak=weak_from_this()](auto ec){if (!ec) if (auto self=weak.lock()) self->end();});
    } else server.rooms.connect(*this);
    std::array<char,32768> chunk;
    while (!ended) {
      auto data=server.budget.make();
      do {
        auto n=co_await socket.async_read_some(net::buffer(chunk),use_awaitable);
        if (!server.budget.append(data,chunk.data(),n)) co_return;
      } while (!socket.is_message_done());
      if (direct && authorized) {
        if (!socket.got_text()) server.relay.packet(*this,std::move(data));
        continue;
      }
      // Signaling/authentication never needs the media path's extra framing allowance.
      if (data->size()>(64u<<10) || (!direct && !socket.got_text())) co_return;
      auto message=socket.got_text()?parse(*data):std::nullopt;
      if (!direct) {
        if (message) server.rooms.message(*this,*message,data->size());
        continue;
      }
      int role=message?server.relay.login(*this,*message):0;
      if (!role) {
        co_await socket.async_close(ws::close_reason{ws::close_code::policy_error,"auth"},use_awaitable);
        co_return;
      }
      authorized=true;
      deadline.cancel();
      send(std::make_shared<std::string>("ok"),false);
    }
  }
};
Task Server::accept() {
  while (true) {
    auto fd=co_await listener.async_accept(use_awaitable);
    if (clients.size()>=512) continue;
    fd.set_option(tcp::no_delay(true));
    auto conn=std::make_shared<Connection>(*this,std::move(fd));
    clients.insert(conn.get());
    net::co_spawn(io,conn->run(),[this,conn](std::exception_ptr){
      clients.erase(conn.get());
      relay.detach(*conn);
      rooms.disconnect(*conn);
      conn->end();
    });
  }
}
}

int main() {
  try {
    boost::asio::io_context io(1);
    sc::Server server(io,sc::Config::load());
    boost::asio::signal_set signals(io,SIGINT,SIGTERM);
    signals.async_wait([&](auto ec,auto){if (!ec) server.stop();});
    bool failed=false;
    auto fail=[&](std::exception_ptr e) {
      if (e && !server.stopping) {
        failed=true;
        signals.cancel();
        server.stop();
      }
    };
    boost::asio::co_spawn(io,server.accept(),fail);
    boost::asio::co_spawn(io,server.sweep(),fail);
    if (server.cfg.directPort) boost::asio::co_spawn(io,server.udpLoop(),fail);
    std::cout<<"listening "<<server.listener.local_endpoint().port()<<std::endl;
    io.run();
    return failed?1:0;
  } catch (const std::exception& e) {
    std::cerr<<"screeen-server: "<<e.what()<<"\n";
    return 1;
  }
}
