#include "../source/server.hpp"


void HandleClose(Channel *channel){
    std::cout << "close:" << channel->Fd() << std::endl;
    channel->Remove();
    delete channel;
}

void HandleRead(Channel *channel){
    int fd = channel->Fd();//获取客户端套接字描述符
    char buf[1024] = {0};//接收缓冲区
    int ret = recv(fd, buf, 1023, 0);//接收客户端发送的数据
    if(ret < 0){
        return HandleClose(channel);
    }
    //启动可写事件
    channel->EnableWrite();
    //打印接收到的数据
    std::cout << buf <<std::endl;
}
void HandleWrite(Channel *channel){
    int fd = channel->Fd();
    const char *data = "hello world";
    int ret = send(fd, data, strlen(data), 0);
    if(ret < 0){
        return HandleClose(channel);
    }
    //关闭可写事件
    channel->DisableWrite();
}

void HandleError(Channel *channel){
    HandleClose(channel);
}
void HandleEvent(Channel *channel){
    std::cout << "有了一个事件" << std::endl;
}



void Acceptor(EventLoop *loop, Channel *lst_channel){
    int fd = lst_channel->Fd();
    int newfd = accept(fd, nullptr, nullptr);
    if(newfd < 0){
        return;
    }
    Channel *channel = new Channel(loop, newfd);
    channel->SetReadCallback(std::bind(HandleRead, channel));
    channel->SetWriteCallback(std::bind(HandleWrite, channel));
    channel->SetCloseCallback(std::bind(HandleClose, channel));
    channel->SetErrorCallback(std::bind(HandleError, channel));
    channel->SetEventCallback(std::bind(HandleEvent, channel));
    channel->EnableRead();
}
int main()
{
    EventLoop loop; 
    Socket lst_sock;
    lst_sock.CreateServer(8500);
    //为监听套接字，创建一个Channel进行事件管理，以及事件的处理
    Channel channel(&loop, lst_sock.Fd());
    channel.SetReadCallback(std::bind(Acceptor, &loop, &channel));
    channel.EnableRead();
    while(1){
        loop.Start();
    }
    lst_sock.Close();
    return 0;
}