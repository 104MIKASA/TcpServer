#include "../source/server.hpp"

int main()
{
    Socket cli_sock;
    cli_sock.CreateClient(8500, "127.0.0.1");
    std::string str = "hello!!";
    cli_sock.Send(str.c_str(), 1023);
    char buf[1024] = {0};
    cli_sock.Recv(buf, sizeof(buf));
    DBG_LOG("%s",buf);
    return 0;
}