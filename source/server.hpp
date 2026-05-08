#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>
#include <cassert>
#include <string>
#include <cstring>
#include <ctime>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <functional>
#include <sys/epoll.h>
#include <unordered_map>
#include <mutex>
#include <thread>
#include <memory>
#include <sys/eventfd.h>
#include <time.h>
#include <sys/timerfd.h>    


#define INF 0
#define DBG 1
#define ERR 2
#define LOG_LEVEL DBG
#define LOG(level, format, ...) do{\
        if(level < LOG_LEVEL) break;\
        time_t t = time(NULL);\
        struct tm *ltm = localtime(&t);\
        char tmp[32] = {0};\
        strftime(tmp, 31, "%H:%M:%S", ltm);\
        fprintf(stdout, "[%s %s:%d]" format "\n", tmp, __FILE__, __LINE__, ##__VA_ARGS__);\
    }while(0)

#define IFN_LOG(format, ...) LOG(INF, format, ##__VA_ARGS__)
#define DBG_LOG(format, ...) LOG(DBG, format, ##__VA_ARGS__)
#define ERR_LOG(format, ...) LOG(ERR, format, ##__VA_ARGS__)


#define BUFFER_DEFAULT_SIZE 1024

class Buffer
{
private:
    std::vector<char> _buffer;//使用vector管理缓冲区数据
    uint64_t _reader_idx;//读偏移
    uint64_t _writer_idx;//写偏移
public:
    //初始化函数
    Buffer():_reader_idx(0), _writer_idx(0),_buffer(BUFFER_DEFAULT_SIZE){}

    char *Begin(){
        return &*_buffer.begin();
    }

    //获取当前写入起始地址
    char *WritePosition(){
        //_buffer的空间起始地址，加上写偏移，就是当前写入起始地址
        return Begin() + _writer_idx;
    }

    //获取当前读取起始地址
    char *ReadPosition(){
        return Begin() + _reader_idx;
    }

    //获取缓冲区末尾空间大小--写偏移之后的空闲空间
    uint64_t TailIdleSize(){
        return _buffer.size() - _writer_idx;
    }

    //获取缓冲区起始空间大小--读偏移之后的空闲空间
    uint64_t HeadIdleSize(){
        return _reader_idx;
    }

    //获取可读数据大小--写偏移-读偏移
    uint64_t ReadAbleSize(){
        return _writer_idx - _reader_idx;
    }

    //将读偏移向后移动
    void MoveReadOffset(uint64_t len){
        //向后移动的长度不能大于可读数据大小
        assert(len <= ReadAbleSize());//
        _reader_idx += len;
    }

    //将写偏移向后移动
    void MoveWriteOffset(uint64_t len){
        //
        assert(len <= TailIdleSize());//
        _writer_idx += len;
    }
    
    //确保可写空间足够（整体空闲空间够了就移动数据，否则就扩容）
    void EnsureWriteSpace(uint64_t len){
        //如果缓冲区末尾空间足够，直接返回
        if(TailIdleSize() >= len){
            return;
        }
        //如果缓冲区起始空间足够，将可读数据复制到缓冲区起始地址
        if(HeadIdleSize() + TailIdleSize() >= len){
            uint64_t rsz = HeadIdleSize() ;//
            std::copy(ReadPosition(), ReadPosition() + rsz, Begin());//将可读数据复制到缓冲区起始地址
            _reader_idx = 0;
            _writer_idx = rsz;
            _buffer.resize(_writer_idx + len);
        }else{
            //扩容
            _buffer.resize(_writer_idx + len);
        }
    }
    //写入数据
    void Write(const void *data, uint64_t len){
        if(len == 0) return;
        EnsureWriteSpace(len);
        const char *d = (const char *)data;
        std::copy(d, d + len, WritePosition());
        //d：源数据起始地址（比如 0x1000）
        //d + len：源数据结束地址（比如 0x1000 + len）
        //WritePosition()：目标缓冲区的起始地址（比如 0x2000）
    }
    void WriteAndPush(void *data, uint64_t len){
        Write(data, len);
        MoveWriteOffset(len);
    }

    void WriteString(const std::string &data){
        return Write(data.c_str(), data.size());
    }
    void WriteStringAndPush(const std::string &data) {
        WriteString(data);
        MoveWriteOffset(data.size());
    }

    void WriteBuffer(Buffer &data){
        return Write(data.ReadPosition(), data.ReadAbleSize());
    }
    void WriteBufferAndPush(Buffer &data){
        WriteBuffer(data);
        MoveWriteOffset(data.ReadAbleSize());
    }
    //读取数据
    void Read(void *buf, uint64_t len){
        //可读数据大小不能小于读取长度
        assert(len <= ReadAbleSize());
        std::copy(ReadPosition(), ReadPosition() + len, (char *)buf);
    }
    void ReadAndPop(void *buf, uint64_t len){
        Read(buf,len);
        MoveReadOffset(len);
    }

    std::string ReadAsString(uint64_t len){
        assert(len <= ReadAbleSize());
        std::string str;
        str.resize(len);
        Read(&str[0], len);
        return str;
    }
    std::string ReadAsStringAndPop(uint64_t len){
        assert(len <= ReadAbleSize());
        std::string str = ReadAsString(len);
        MoveReadOffset(len);
        return str;
    }

    char *FindCRLF(){
        char *res = (char*)memchr(ReadPosition(), '\n', ReadAbleSize());
        return res;
    }

    std::string GetLine(){
        char *pos= FindCRLF();
        if(pos == nullptr){
            return "";
        }
        //+1 是为了包含\n字符
        return ReadAsString(pos - ReadPosition() + 1);
    }
    //清空缓冲区
    void Clear(){
        _reader_idx = 0;
        _writer_idx = 0;
    }
};

#define MAX_LISTEN 1024
class Socket{
private:
    int _sockfd;
public:
    Socket():_sockfd(-1){}
    Socket(int fd):_sockfd(fd){}
    ~Socket(){Close();}
    int Fd(){return _sockfd;}
	//创建套接字
    bool Create(){
        //int socket(int domain, int type, int protocol);
        //domain：协议族，AF_INET表示IPv4
        //type：套接字类型，SOCK_STREAM表示流式套接字
        //protocol：协议，0表示默认协议
        //返回值：套接字描述符，-1表示失败
        //如果失败，会设置errno为错误码
        //如果成功，会返回套接字描述符
        _sockfd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (_sockfd < 0){
            ERR_LOG("create socket failed");
            return false;
        }
        return true;
    }
	//绑定地址信息
    bool Bind(const std::string &ip, uint16_t port){
        struct sockaddr_in addr;//绑定地址信息
        addr.sin_family = AF_INET;//协议族，AF_INET表示IPv4
        addr.sin_addr.s_addr = inet_addr(ip.c_str());//将字符串转换为IP地址
        addr.sin_port = htons(port);//将端口号转换为网络字节序
        //将绑定地址信息绑定到套接字
        //返回值：0表示成功，-1表示失败
        //如果失败，会设置errno为错误码
        socklen_t len = sizeof(struct sockaddr_in);//绑定地址信息的大小
        //int bind(int sockfd, const struct sockaddr *addr, socklen_t addrlen);
        int ret = bind(_sockfd, (struct sockaddr *)&addr, len);//将绑定地址信息绑定到套接字
        if(ret < 0){
            ERR_LOG("bind failed");
            return false;
        }
        return true;
    }
	// 开始监听
    bool Listen(int backlog = MAX_LISTEN){
        //int listen(int sockfd, int backlog)
        int ret = listen(_sockfd, backlog);//将套接字设置为监听状态，backlog：最大连接数
        if(ret < 0){
            ERR_LOG("listen failed");
            return false;
        }
        //如果成功，会返回0
        return true;
    }
	// 向服务器发起连接
    bool Connect(const std::string &ip, uint16_t port){
        struct sockaddr_in addr;//绑定地址信息
        addr.sin_family = AF_INET;//协议族，AF_INET表示IPv4
        addr.sin_addr.s_addr = inet_addr(ip.c_str());//将字符串转换为IP地址
        addr.sin_port = htons(port);//将端口号转换为网络字节序
        socklen_t len = sizeof(struct sockaddr_in);//绑定地址信息的大小
        //int connect(int sockfd, struct sockaddr*addr, socklen_t len);
        int ret = connect(_sockfd, (struct sockaddr *)&addr, len);//将绑定地址信息绑定到套接字
        if(ret < 0){
            ERR_LOG("connect failed");
            return false;
        }
        return true;
    }
	// 获取新连接
    int Accept(){
        //int accept(int sockfd, struct sockaddr *addr, socklen_t *len);
        int newfd = accept(_sockfd, nullptr, nullptr);//等待新连接
        if(newfd < 0){
            ERR_LOG("accept failed");
            return -1;
        }
        return newfd;
    }
	// 接收数据
    ssize_t Recv(void *buf, size_t len, int flag = 0){
        //ssize_t recv(int sockfd, void *buf, size_t len, int flag);
        ssize_t ret = recv(_sockfd, buf, len, flag) ;
        if (ret < 0) {
            //如果errno是EAGAIN或EWOULDBLOCK，说明是非阻塞套接字，没有数据可读
            //EAGAIN：非阻塞套接字，没有数据可读
            //EWOULDBLOCK：非阻塞套接字，没有数据可读，但是连接没有断开
            if(errno == EAGAIN || errno == EWOULDBLOCK){
                return 0;//没有接收到数据
            }
            ERR_LOG("recv failed");
            return -1;
        }
        return ret;
    }
    //非阻塞接收数据
    ssize_t NonBlockRecv(void *buf, size_t len, int flag = 0){
        return Recv(buf, len, flag);
    }

	// 发送数据
    ssize_t Send(const void *buf, size_t len, int flag = 0){
        //ssize_t send(int sockfd, const void *buf, size_t len, int flag);
        ssize_t ret = send(_sockfd, buf, len, flag) ;
        if (ret < 0) {
            if(errno == EAGAIN || errno == EWOULDBLOCK){
                return 0;
            }
            ERR_LOG("send failed");
            return -1;
        }
        return ret;
    }
    //非阻塞发送数据
    ssize_t NonBlockSend(void *buf, size_t len, int flag = 0){
        return Send(buf, len, MSG_DONTWAIT);
    }

	// 关闭套接字
    void Close(){
        if(_sockfd != -1){
            close(_sockfd);
            _sockfd = -1;
        }
    }
	// 创建一个服务端连接
    bool CreateServer(uint16_t port, const std::string &ip = "0.0.0.0", bool block_flag = false){
        //1.创建套接字, 2.绑定地址信息, 3.开始监听, 4.设置非阻塞属性, 5.设置套接字选项---开启地址端口重用
        if(!Create()) return false;
        if(block_flag) NonBlock();
        if(!Bind(ip, port)) return false;
        if(!Listen()) return false;
        ReuseAddress();
        return true;
    }
	// 创建一个客户端连接   
    bool CreateClient(uint16_t port, const std::string &ip){
        //1.创建套接字， 2.指向连接服务器
        if (Create() == false) return false; 
        if (Connect(ip, port) == false) return false;
        return true;
    }

    //设置套接字选项---开启地址端口重用
    void ReuseAddress(){
        //int setsockopt(int sockfd, int level, int optname, const void *optval, socklen_t optlen);
        //int setsockopt(int sockfd, int level, int optname, void *val, int vallen);
        //setsockopt：设置套接字选项
        //level：协议族，SOL_SOCKET表示套接字选项
        //optname：选项名称，SO_REUSEADDR表示开启地址端口重用
        //val：选项值，1表示开启，0表示关闭
        //vallen：选项值的大小，sizeof(int)表示1个int类型
        int val = 1;//开启地址端口重用
        //SO_REUSEADDR，允许重用处于 TIME_WAIT 状态的本地地址和端口。
        setsockopt(_sockfd, SOL_SOCKET, SO_REUSEADDR, (void*)&val, sizeof(int));
        val = 1;//开启端口重用
        //SO_REUSEPORT，允许多个套接字绑定到完全相同的 IP 和端口，用于实现多进程/多线程负载均衡（Linux 3.9+ 支持）。
        setsockopt(_sockfd, SOL_SOCKET, SO_REUSEPORT, (void*)&val, sizeof(int));
    }
    //设置套接字阻塞属性---设置为非阻塞
    void NonBlock(){
        //int fcntl(int fd, int cmd, ... /* arg */ );
        //fd：文件描述符，_sockfd表示套接字描述符
        //cmd：命令，F_GETFL表示获取文件状态标志
        //arg：参数，0表示获取文件状态标志
        //返回值：文件状态标志，-1表示失败
        //如果失败，会设置errno为错误码
        int flag = fcntl(_sockfd, F_GETFL, 0);
        fcntl(_sockfd, F_SETFL, flag | O_NONBLOCK);
    }
};


//类的声明
class Poller;
class EventLoop;
//对描述符的监控事件做管理
class Channel{
private:
    int _fd;
    EventLoop *_loop;
    uint32_t _events;//当前需要监控的事件
    uint32_t _revents;//当前连接触发的事件
    using EventCallback = std::function<void()>;
    EventCallback _read_callback;
    EventCallback _write_callback;
    EventCallback _error_callback;
    EventCallback _close_callback;
    EventCallback _event_callback;
public:
    Channel(EventLoop *loop, int fd):_fd(fd), _events(0), _revents(0), _loop(loop){}
    int Fd(){ return _fd; }
    void SetREvents(uint32_t revents){ _revents = revents; }
    uint32_t Events(){ return _events; }
    void SetReadCallback(const EventCallback &cb){ _read_callback = cb;}//设置可读事件回调函数
    void SetWriteCallback(const EventCallback &cb){ _write_callback = cb;}//设置可写事件回调函数
    void SetErrorCallback(const EventCallback &cb){ _error_callback = cb;}//设置错误事件回调函数
    void SetCloseCallback(const EventCallback &cb){ _close_callback = cb;}//设置挂断事件回调函数
    void SetEventCallback(const EventCallback &cb){ _event_callback = cb;}//设置任意事件回调函数
    //判断是否可读
    bool ReadAble(){ return (_events & EPOLLIN); }
    //判断是否可写
    bool WriteAble(){ return (_events & EPOLLOUT); }
    //对描述符监控可读
    void EnableRead(){ _events |= EPOLLIN; Update(); }
    //对描述符监控可写
    void EnableWrite(){ _events |= EPOLLOUT;Update(); }
    //解除可读事件监控
    void DisableRead(){ _events &= ~EPOLLIN; Update(); }
    //解除可写事件监控
    void DisableWrite(){ _events &= ~EPOLLOUT; Update(); }
    //解除所有事件监控
    void DisableAll(){ _events = 0; Update(); }
    //移除描述符的监控事件
    void Remove();
    //更新描述符的监控事件
    void Update();
    //处理事件
    void HandleEvent(){
        if((_revents & EPOLLIN) && (_revents & EPOLLHUP) || (_revents & EPOLLPRI)){
            if(_read_callback)
            {
                 _read_callback();
            }
        }
        /*有可能会释放连接的操作事件，一次只处理一个*/
        if (_revents & EPOLLOUT) {
            if (_write_callback) 
            {
                _write_callback();
            }
        }else if (_revents & EPOLLERR) {
            if (_error_callback) 
            {
                _error_callback();//一旦出错，就会释放连接，因此要放到前边调用任意回调
            }
        }else if (_revents & EPOLLHUP) {
            if (_close_callback) 
            {
                _close_callback();
            }
        }
        if (_event_callback) 
        {
            _event_callback();
        }
    }

    //1.事件管理
    // 描述符是否可读
    // 描述符是否可写
    // 对描述符监控可读
    // 对描述符监控可写
    // 解除可读事件监控
    // 解除可写事件监控
    // 解除所有事件监控
    //2.事件处理
    //需要处理的事件：可读，可写，挂断，错误， 任意
    //事件处理的回调函数
};

#define MAX_EPOLLEVENTS 1024
//对任意的描述符进行IO事件监控
class Poller{
private:
    int _epfd;
    struct epoll_event _evs[MAX_EPOLLEVENTS];//epoll事件数组
    std::unordered_map<int, Channel *> _channels;//描述符到channel的映射
    //key：描述符，value：channel
    //如果描述符在监控列表中，_channels中就会有对应的channel
    //如果描述符不在监控列表中，_channels中就不会有对应的channel

private:
    //对epoll封装
    void Update(Channel *channel, int op){
        //epoll_ctl(int epfd, int op, int fd, struct epoll_event *event)
        //epfd：epoll描述符，_epfd表示epoll描述符
        //op：操作，EPOLL_CTL_ADD表示添加事件监控，EPOLL_CTL_MOD表示修改事件监控，EPOLL_CTL_DEL表示移除事件监控
        //fd：描述符，_fd表示描述符
        //event：事件监控结构体，_events表示需要监控的事件，_data表示用户数据
        int fd = channel->Fd();
        struct epoll_event ev;
        ev.data.fd = fd;
        ev.events = channel->Events();
        int ret = epoll_ctl(_epfd, op, fd, &ev);
        if(ret < 0){
            ERR_LOG("epoll_ctl failed");
        }
        return ;
    }
    //判断一个channel是否在监控列表中
    bool HasChannel(Channel *channel){
        auto t = _channels.find(channel->Fd());
        if(t == _channels.end()){
            return false;
        }
        return true;
    }
public:
    Poller(){
        _epfd = epoll_create1(EPOLL_CLOEXEC);
        if(_epfd < 0){
            ERR_LOG("epoll_create1 failed");
            abort();//退出程序
        }
    }
    //添加或修改事件监控
    void UpdateEvent(Channel *channel){
        bool ret = HasChannel(channel);
        if(ret == false){
            //不存在，添加事件监控
            _channels.insert(std::make_pair(channel->Fd(), channel));
            return Update(channel, EPOLL_CTL_ADD);
        }
        return Update(channel, EPOLL_CTL_MOD);
        
    }
    //移除事件监控
    void RemoveEvent(Channel *channel){
        auto it = _channels.find(channel->Fd());
        if(it != _channels.end()){
            _channels.erase(it);
        }
        Update(channel, EPOLL_CTL_DEL);

    }
    //开始监控，返回活跃连接
    void Poll(std::vector<Channel*> *active){
        //int epoll_wait(int epfd, struct epoll_event *events, int maxevents, int timeout);
        //epfd：epoll描述符，_epfd表示epoll描述符
        //events：事件监控数组，_evs表示事件监控数组
        //maxevents：最大监控事件数量，MAX_EPOLLEVENTS表示最大监控事件数量
        //timeout：超时时间，-1表示无限等待
        //返回值：活跃连接数量，-1表示失败
        //如果失败，会设置errno为错误码
        int nfds = epoll_wait(_epfd, _evs, MAX_EPOLLEVENTS, -1);
        if(nfds < 0){
            if(errno == EINTR){
                return ;
            }
            ERR_LOG("EPOLL WAIT ERROR:%s\n", strerror(errno));
            abort();//退出程序
        }
        //遍历活跃连接，将活跃连接的事件添加到active中
        for(int i = 0; i < nfds; i++){
            //根据描述符找到对应的channel
            auto it = _channels.find(_evs[i].data.fd);
            //如果channel不存在，说明是错误事件，直接跳过
            assert(it != _channels.end());
            //设置活跃连接的事件
            it->second->SetREvents(_evs[i].events);
            //将活跃连接添加到active中
            active->push_back(it->second);
        }
        return ;
    }
};

using TaskFunc = std::function<void()>;
using ReleaseFunc = std::function<void()>;
class TimerTask{
private:
    uint64_t _id;       // 定时器任务对象ID
    uint32_t _timeout;  //定时任务的超时时间
    bool _canceled;     // false-表示没有被取消， true-表示被取消
    TaskFunc _task_cb;  //定时器对象要执行的定时任务
    ReleaseFunc _release; //用于删除TimerWheel中保存的定时器对象信息
public:
    TimerTask(uint64_t id, uint32_t delay, const TaskFunc &cb): 
        _id(id), _timeout(delay), _task_cb(cb), _canceled(false) {}
    ~TimerTask() { 
        if (_canceled == false) _task_cb(); 
        _release(); 
    }
    void Cancel() { _canceled = true; }
    void SetRelease(const ReleaseFunc &cb) { _release = cb; }
    uint32_t DelayTime() { return _timeout; }
};

class TimerWheel {
private:
    using WeakTask = std::weak_ptr<TimerTask>;
    using PtrTask = std::shared_ptr<TimerTask>;
    int _tick;      //当前的秒针，走到哪里释放哪里，释放哪里，就相当于执行哪里的任务
    int _capacity;  //表盘最大数量---其实就是最大延迟时间
    std::vector<std::vector<PtrTask>> _wheel;
    std::unordered_map<uint64_t, WeakTask> _timers;

    EventLoop *_loop;
    int _timerfd;//定时器描述符
    std::unique_ptr<Channel> _timer_channel;
private:
    void RemoveTimer(uint64_t id) {
        auto it = _timers.find(id);
        if (it != _timers.end()) {
            _timers.erase(it);
        }
    }
    static int CreateTimerfd() {
        int timerfd = timerfd_create(CLOCK_MONOTONIC, 0);
        if (timerfd < 0) {
        ERR_LOG("timerfd_create error");
        abort();
        }
        // int timerfd_settime(int fd, int flags, struct itimerspec *new,
        // struct itimerspec *old);
        struct itimerspec itime;
        itime.it_value.tv_sec = 1;
        itime.it_value.tv_nsec = 0; // 第一次超时时间为1s后
        itime.it_interval.tv_sec = 1;
        itime.it_interval.tv_nsec = 0; // 第一次超时后，每次超时的间隔时
        timerfd_settime(timerfd, 0, &itime, NULL);
        return timerfd;
    }
    int ReadTimefd(){
        uint64_t times;
        //有可能因为其他描述符的事件处理花费事件比较长，然后在处理定时器描述符事件的时候，有可能就已经超时了很多次
        //read读取到的数据times就是从上一次read之后超时的次数
        int ret = read(_timerfd, &times, 8);
        if (ret < 0) {
            ERR_LOG("READ TIMEFD FAILED!");
            abort();
        }
        return times;
    }

    //这个函数应该每秒钟被执行一次，相当于秒针向后走了一步
    void RunTimerTask() {
        _tick = (_tick + 1) % _capacity;
        _wheel[_tick].clear();//清空指定位置的数组，就会把数组中保存的所有管理定时器对象的shared_ptr释放掉
    }
    void OnTime(){
        ReadTimefd();
        RunTimerTask();
    }
    void TimerAddInLoop(uint64_t id, uint32_t delay, const TaskFunc &cb) {
      PtrTask pt(new TimerTask(id, delay, cb));
      pt->SetRelease(std::bind(&TimerWheel::RemoveTimer, this, id));
      int pos = (_tick + delay) % _capacity;
      _wheel[pos].push_back(pt);
      _timers[id] = WeakTask(pt);
    }
    void TimerRefreshInLoop(uint64_t id) {
        //通过保存的定时器对象的weak_ptr构造一个shared_ptr出来，添加到轮子中
        auto it = _timers.find(id);
        if (it == _timers.end()) {
            return;//没找着定时任务，没法刷新，没法延迟
        }
        PtrTask pt = it->second.lock();//lock获取weak_ptr管理的对象对应的shared_ptr
        int delay = pt->DelayTime();
        int pos = (_tick + delay) % _capacity;
        _wheel[pos].push_back(pt);
    }
    void TimerCancelInLoop(uint64_t id) {
        auto it = _timers.find(id);
        if (it == _timers.end()) {
            return;//没找着定时任务，没法刷新，没法延迟
        }
        PtrTask pt = it->second.lock();
        if (pt) pt->Cancel();
    }
public:
    TimerWheel(EventLoop *loop):_capacity(60), _tick(0), _wheel(_capacity), 
    _loop(loop), _timerfd(CreateTimerfd()), _timer_channel(new Channel(_loop, _timerfd))
    {
        _timer_channel->SetReadCallback(std::bind(&TimerWheel::OnTime, this));
        _timer_channel->EnableRead();//启动读事件监控
    }
    /*定时器中有个_timers成员，定时器信息的操作有可能在多线程中进行，因此需要考虑线程安全问题*/
    /*如果不想加锁，那就把对定期的所有操作，都放到一个线程中进行*/
    void TimerAdd(uint64_t id, uint32_t delay, const TaskFunc &cb);
    //刷新/延迟定时任务
    void TimerRefresh(uint64_t id);
    void TimerCancel(uint64_t id);
    /*这个接口存在线程安全问题--这个接口实际上不能被外界使用者调用，只能在模块内，在对应的EventLoop线程内执行*/
    bool HasTimer(uint64_t id) {
        auto it = _timers.find(id);
            if (it == _timers.end()) {
                return false;
            }
            return true;
    }
};

class EventLoop{
private:
    using Functor = std::function<void()>;
    std::thread::id _thread_id;//事件循环线程ID
    int _event_fd;//eventfd唤醒IO事件监控有可能导致的阻塞
    std::unique_ptr<Channel> _event_channel;
    Poller _poller;
    std::vector<Functor> _tasks;//任务队列
    std::mutex _mutex;

    TimerWheel _timer_wheel;//定时器模块
public:
    void RunAllTask(){
        std::vector<Functor> functor;
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _tasks.swap(functor);
        }
        for(auto &i : functor){
            i();
        }
        return ;
    }
    static int CreateEventFd(){
        int efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if(efd < 0){
            ERR_LOG("Create EventFd failed");
            abort();//退出程序
        }
        return efd;
    }
    void ReadEventfd(){
        uint64_t res = 0;
        int ret = read(_event_fd, &res, sizeof(res));
        if(ret < 0){
            // //EINTR -- 被信号打断；   EAGAIN -- 表示无数据可读
            if(errno == EINTR || errno == EAGAIN){
                //如果读取失败，说明是被中断，直接返回
                return ;
            }
            ERR_LOG("Read EventFd failed");
            abort();//退出程序
        }
        return ;
       }
    void WakeUpEventFd(){
        uint64_t val = 1;
        int ret = write(_event_fd, &val, sizeof(val));
        if(ret < 0){
            if(errno == EINTR){
                //如果写入失败，说明是被中断，直接返回
                return ;
            }
            ERR_LOG("Write EventFd failed");    
            abort();//退出程序
        }
        return ;
       }
public:
    //事件循环构造函数
    EventLoop():_thread_id(std::this_thread::get_id()),
                _event_fd(CreateEventFd()),
                _event_channel(new Channel(this, _event_fd)),
                _timer_wheel(this)
                {
                    //给eventfd添加可读回调函数，读取eventfd事件通知次数
                    _event_channel->SetReadCallback(std::bind(&EventLoop::ReadEventfd, this));
                    //启动监控eventfd的可读事件
                    _event_channel->EnableRead();
                    
                }

    void Start(){
        //1.事件监控
        std::vector<Channel*> active;
        _poller.Poll(&active);
        //2.事件处理
        for(auto &i : active){
            i->HandleEvent();
        }
        //3.执行任务
        RunAllTask();
    }
    //判断是否在当前线程中
    bool IsInLoop(){
        return _thread_id == std::this_thread::get_id();
    }
    //判断将要执行的任务是否处于当前线程中，如果是则执行，不是则压入队列
    void RunInLoop(const Functor &cb){
        if(IsInLoop()){
           return cb();
        }
        else{
            return QueueInLoop(cb);
        }
    }
    //将任务压入队列
    void QueueInLoop(const Functor &cb){
        {
            std::unique_lock<std::mutex> _lock(_mutex);
            _tasks.push_back(cb);
        }
        //唤醒有可能因为没有事件就绪，而导致的epoll阻塞
        WakeUpEventFd();
    }
    //更新事件监控
    void UpdateEvent(Channel *channel){
        return _poller.UpdateEvent(channel);
    }

    //移除事件监控
    void RemoveEvent(Channel *channel){
        return _poller.RemoveEvent(channel);
    }
    void TimerAdd(uint64_t id, uint32_t delay, const TaskFunc &cb){
        return _timer_wheel.TimerAdd(id, delay, cb);
    }
    void TimerRefresh(uint64_t id){
        return _timer_wheel.TimerRefresh(id);
    }
    void TimerCancel(uint64_t id){
        return _timer_wheel.TimerCancel(id);
    }
    bool HasTimer(uint64_t id){
        return _timer_wheel.HasTimer(id);
    }
};

class Any{
    private:
        class holder {
            public:
                virtual ~holder() {}
                virtual const std::type_info& type() = 0;
                virtual holder *clone() = 0;
        };
        template<class T>
        class placeholder: public holder {
            public:
                placeholder(const T &val): _val(val) {}
                // 获取子类对象保存的数据类型
                virtual const std::type_info& type() { return typeid(T); }
                // 针对当前的对象自身，克隆出一个新的子类对象
                virtual holder *clone() { return new placeholder(_val); }
            public:
                T _val;
        };
        holder *_content;
    public:
        Any():_content(NULL) {}
        template<class T>
        Any(const T &val):_content(new placeholder<T>(val)) {}
        Any(const Any &other):_content(other._content ? other._content->clone() : NULL) {}
        ~Any() { delete _content; }

        Any &swap(Any &other) {
            std::swap(_content, other._content);
            return *this;
        }

        // 返回子类对象保存的数据的指针
        template<class T>
        T *get() {
            //想要获取的数据类型，必须和保存的数据类型一致
            assert(typeid(T) == _content->type());
            return &((placeholder<T>*)_content)->_val;
        }
        //赋值运算符的重载函数
        template<class T>
        Any& operator=(const T &val) {
            //为val构造一个临时的通用容器，然后与当前容器自身进行指针交换，临时对象释放的时候，原先保存的数据也就被释放
            Any(val).swap(*this);
            return *this;
        }
        Any& operator=(const Any &other) {
            Any(other).swap(*this);
            return *this;
        }
};
class Connection;
//DISCONECTED -- 连接关闭状态；   CONNECTING -- 连接建立成功-待处理状态
//CONNECTED -- 连接建立完成，各种设置已完成，可以通信的状态；  DISCONNECTING -- 待关闭状态
typedef enum { DISCONNECTED, CONNECTING, CONNECTED, DISCONNECTING}ConnStatu;//连接状态的枚举类型
using PtrConnection = std::shared_ptr<Connection>;//连接的智能指针类型
class Connection: public std::enable_shared_from_this<Connection> {
private:
    uint64_t _conn_id;//连接ID
    int _sockfd;//socket文件描述符
    bool _enable_inactive_release;//是否启动了非活跃连接超时销毁的判断标志
    EventLoop *_loop;//事件循环的指针，用于在事件循环中调用回调函数
    ConnStatu _statu;//连接状态
    Socket _socket;//套接字操作的管理
    Channel _channel;//连接的事件管理
    Buffer _in_buffer;//输入缓冲区
    Buffer _out_buffer;//输出缓冲区
    Any _context;//请求的接收处理上下文

    //这四个回调函数，是让服务器模块来设置的
    using ConnectionCallback = std::function<void(const PtrConnection&)>;//连接的回调函数类型
    using MessageCallback = std::function<void(const PtrConnection&, Buffer *)>;//消息的回调函数类型
    using ClosedCallback = std::function<void(const PtrConnection&)>;
    using AnyEventCallback = std::function<void(const PtrConnection&)>;

    ConnectionCallback _connect_callback;//连接的回调函数
    MessageCallback _message_callback;//消息的回调函数
    ClosedCallback _closed_callback;//关闭的回调函数
    AnyEventCallback _event_callback;//任意事件的回调函数
    /*组件内的连接关闭回调--组件内设置的，因为服务器组件内会把所有的连接管理起来，一旦某个连接要关闭*/
    /*就应该从管理的地方移除掉自己的信息*/
    ClosedCallback _server_closed_callback;//服务器关闭的回调函数
private:
    //五个channel的回调函数
    void HandleRead();//处理读事件的回调函数
    void HandleWrite();//处理写事件的回调函数
    void HandleClose();//处理关闭事件的回调函数
    void HandleError();//处理错误事件的回调函数
    void HandleEvent();//处理任意事件的回调函数

    void EstablishedInLoop();//连接获取之后，所处的状态下要进行各种设置（启动读监控,调用回调函数）
    void SendInLoop(char *data, size_t len);//发送数据,将数据发送输出缓冲区，但是要在线程安全的环境中调用
    void Release();//释放连接
    void ShutdownInLoop();//关闭连接，但是要在线程安全的环境中调用，关闭连接后，会调用关闭的回调函数
    void EnableInactiveReleaseInLoop(int sec);//启用非活跃连接超时销毁的判断，但是要在线程安全的环境中调用
    void CancelInactiveReleaseInLoop();//取消非活跃连接超时销毁的判断，但是要在线程安全的环境中调用
    void UpgradeInLoop(const Any &context,
                    const ConnectionCallback &conn,
                    const MessageCallback &msg, 
                    const ClosedCallback &closed,
                    const AnyEventCallback &event);//切换协议--重置上下文，但是要在线程安全的环境中调用



public:
    Connection(EventLoop *loop, uint64_t conn_id, int sockfd):_conn_id(conn_id), _sockfd(sockfd),
            _enable_inactive_release(false), _loop(loop), _statu(CONNECTING), _socket(_sockfd),
            _channel(loop, _sockfd){}
    ~Connection();
    int Fd();//返回socket文件描述符
    int Id();//返回连接ID
    bool Connected();//返回连接状态
    void SetConnected(const Any &connected);//设置连接状态
    Any *GetContext();//获取上下文
    void SetConnectedCallback(const ConnectionCallback &conn);//设置连接的回调函数
    void SetMessageCallback(const MessageCallback &msg);//设置消息的回调函数
    void SetClosedCallback(const ClosedCallback &closed);//设置关闭的回调函数
    void SetAnyEventCallback(const AnyEventCallback &event);//设置任意事件的回调函数
    void Established();
    void Send(char *data, size_t len);//发送数据,将数据发送输出缓冲区
    void Shutdown();//提供关闭接口
    void EnableInactiveRelease();//启用非活跃连接超时销毁的判断
    void CancelInactiveRelease();//取消非活跃连接超时销毁的判断
    void Upgrade(const Any &context,const ConnectionCallback &conn, const MessageCallback &msg, 
                 const ClosedCallback &closed, const AnyEventCallback &event);//切换协议--重置上下文



};

void Channel::Remove(){
    _loop->RemoveEvent(this);
}

void Channel::Update( ){
    return _loop->UpdateEvent(this);
}

void TimerWheel::TimerAdd(uint64_t id, uint32_t delay, const TaskFunc &cb) {
    _loop->RunInLoop(std::bind(&TimerWheel::TimerAddInLoop, this, id, delay, cb));
}
//刷新/延迟定时任务
void TimerWheel::TimerRefresh(uint64_t id) {
    return _loop->RunInLoop(std::bind(&TimerWheel::TimerRefreshInLoop, this, id));
}
void TimerWheel::TimerCancel(uint64_t id) {
    return _loop->RunInLoop(std::bind(&TimerWheel::TimerCancelInLoop, this, id));
}