#include <any>
#include <iostream>
#include <string>

int main()
{
    std::any any = 10;
    int *p1 = std::any_cast<int>(&any);
    std::cout << *p1 << std::endl;

    any = std::string("hello");
    std::string *p2 = std::any_cast<std::string>(&any);
    std::cout << *p2 << std::endl;
    return 0;
}
