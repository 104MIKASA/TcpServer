#include <functional>
#include <unordered_map>
#include <vector>
#include <memory>
#include <cstdint>
#include <iostream>

using TaskFunc = std::function<void()>;
using ReleaseFunc = std::function<void()>;

class TimerTask
{
private:
    uint64_t _id;
    uint32_t _timeout;
    TaskFunc _task_cb;
    ReleaseFunc _release;
public:
    TimerTask(uint64_t id, uint32_t delay, const TaskFunc &task_cb, ReleaseFunc release = nullptr):
    _id(id), _timeout(delay), _task_cb(task_cb), _release(release)
    {
    }
    ~TimerTask()
    {
        _task_cb();
        _release();
    }

    void SetRelease(const ReleaseFunc &cb){
        _release = cb;
    }

    uint32_t DelayTime(){
        return _timeout;
    }
};

class TimerWheel
{
private:
    using WeakTask = std::weak_ptr<TimerTask>;
    using PtrTask = std::shared_ptr<TimerTask>;
    int _tick;
    int _capacity;
    std::vector<std::vector<PtrTask>> _wheel;
    std::unordered_map<uint64_t, WeakTask> _timers;
private:
    void RemoveTask(uint64_t id){
        auto it = _timers.find(id);
        if(it != _timers.end()){
            _timers.erase(it);
        }
    }
public:
    TimerWheel(int capacity)
     : _capacity(capacity), _tick(60)
     {}
    //添加一个定时任务
    void TimerAdd(uint64_t id, uint32_t delay, const TaskFunc &task_cb){
        PtrTask pt(new TimerTask(id, delay, task_cb));
       pt->SetRelease(std::bind(&TimerWheel::RemoveTask, this, id));
       _timers[id] = WeakTask(pt);
       int pos = (_tick + delay) % _capacity;
       _wheel[pos].push_back(pt);
       _timers[id] = WeakTask(pt);
    }


    //刷新定时任务
    void TimerRefresh(uint64_t id){
        //通过保存的定时器对象的weak_ptr获取定时器对象的shared_ptr，添加到定时器轮中
        auto it = _timers.find(id);
        if(it == _timers.end()){
            return;
        }
        PtrTask pt = it->second.lock();
        int delay = pt->DelayTime();
        int pos = (_tick + delay) % _capacity;
        _wheel[pos].push_back(pt);
    }
    //秒针向后走一步
    void RunTimerTask(){
        _tick = (_tick + 1) % _capacity;
        _wheel[_tick].clear();//清除当前秒针指向的位置上的定时任务
    }
};

