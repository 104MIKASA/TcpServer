//正则表达式分离http请求行
#include <regex>
#include <string>
#include <iostream>

int main()
{
    std::string str = "GET /test/login?username=admin&password=123456 HTTP/1.1";
    std::smatch matches;//smatch是正则表达式的匹配结果类，用于存储匹配结果
    //请求方法的匹配
    std::regex e("(GET|HEAD|POST|PUT|DELETE) ([^?]*)\\?(.*) (HTTP/1\\.[01])");//regex是正则表达式类，e是正则表达式对象
    //GET|HEAD|POST|PUT|DELETE   表示匹配并提取其中任意一个字符串
    //[^?]*     [^?]匹配非问号字符， 后边的*表示0次或多次
    //\\?(.*)   \\?  表示原始的？字符 (.*)表示提取?之后的任意字符0次或多次，知道遇到空格
    //HTTP/1\\.[01]  表示匹配以HTTP/1.开始，后边有个0或1的字符串
    //(?:\n|\r\n)?   （?: ...） 表示匹配某个格式字符串，但是不提取， 最后的？表示的是匹配前边的表达式0次或1次
    bool ret = std::regex_match(str, matches, e);//e是正则表达式，str是待匹配的字符串，matches是匹配结果
    
    if(ret == false){
        return -1;
    }
    for (auto &i : matches){
        std::cout << i << std::endl;
    }
    return 0;
}

