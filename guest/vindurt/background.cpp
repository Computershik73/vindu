// Background tasks: Windows.ApplicationModel.Background. In Windows a broker, a service that the phone's packages have only for the whole
// system, keeps them and wakes the app's process by triggers. Here an app may register what it likes and is told that it may; nothing
// wakes it yet.
#include "rt.h"
#include <windows.applicationmodel.background.h>

namespace BG = ABI::Windows::ApplicationModel::Background;
namespace WF = ABI::Windows::Foundation;
#define NS "Windows.ApplicationModel.Background."
#define WIDE_(x) L##x
#define WIDE(x) WIDE_(x)

typedef __FIAsyncOperation_1_Windows__CApplicationModel__CBackground__CBackgroundAccessStatus AccessOperation;
typedef __FIAsyncOperationCompletedHandler_1_Windows__CApplicationModel__CBackground__CBackgroundAccessStatus AccessHandler;
typedef __FIKeyValuePair_2_GUID_Windows__CApplicationModel__CBackground__CIBackgroundTaskRegistration TaskPair;
typedef __FIIterator_1___FIKeyValuePair_2_GUID_Windows__CApplicationModel__CBackground__CIBackgroundTaskRegistration TaskIterator;
typedef __FIIterable_1___FIKeyValuePair_2_GUID_Windows__CApplicationModel__CBackground__CIBackgroundTaskRegistration TaskIterable;
typedef __FIMapView_2_GUID_Windows__CApplicationModel__CBackground__CIBackgroundTaskRegistration TaskMap;

#define PLAIN(who, I)                                                                                                      \
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {                                                             \
        *o = nullptr;                                                                                                      \
        if (i != __uuidof(I) && i != __uuidof(IInspectable) && i != __uuidof(IUnknown) && i != __uuidof(IAgileObject)) return refuse(who, i); \
        *o = static_cast<I *>(this);                                                                                       \
        AddRef();                                                                                                          \
        return S_OK;                                                                                                       \
    }
#define FACTORY(who, I)                                                                                                    \
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {                                                             \
        *o = nullptr;                                                                                                      \
        if (i == __uuidof(I)) *o = static_cast<I *>(this);                                                                 \
        else if (i == __uuidof(IActivationFactory) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<IActivationFactory *>(this); \
        else return refuse(who, i);                                                                                        \
        AddRef();                                                                                                          \
        return S_OK;                                                                                                       \
    }

// ---- may the app ----
class Allowed final : public AccessOperation, public IAsyncInfo {
    LONG refs = 1;
    AccessHandler *handler = nullptr;
public:
    ~Allowed() { if (handler) handler->Release(); }
    INSPECTABLE(L"Windows.Foundation.IAsyncOperation`1<Windows.ApplicationModel.Background.BackgroundAccessStatus>")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(AccessOperation) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<AccessOperation *>(this);
        else if (i == __uuidof(IAsyncInfo)) *o = static_cast<IAsyncInfo *>(this);
        else return refuse("Allowed", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP put_Completed(AccessHandler *h) override {
        handler = h;
        if (h) { h->AddRef(); h->Invoke(this, AsyncStatus::Completed); }
        return S_OK;
    }
    STDMETHODIMP get_Completed(AccessHandler **h) override { *h = handler; if (handler) handler->AddRef(); return S_OK; }
    STDMETHODIMP GetResults(BG::BackgroundAccessStatus *s) override { *s = BG::BackgroundAccessStatus_AllowedSubjectToSystemPolicy; return S_OK; }
    STDMETHODIMP get_Id(unsigned *id) override { *id = 1; return S_OK; }
    STDMETHODIMP get_Status(AsyncStatus *s) override { *s = AsyncStatus::Completed; return S_OK; }
    STDMETHODIMP get_ErrorCode(HRESULT *e) override { *e = S_OK; return S_OK; }
    STDMETHODIMP Cancel() override { return S_OK; }
    STDMETHODIMP Close() override { return S_OK; }
};
class Execution final : public IActivationFactory, public BG::IBackgroundExecutionManagerStatics {
    LONG refs = 1;
public:
    INSPECTABLE(WIDE(NS "BackgroundExecutionManager"))
    FACTORY("Execution", BG::IBackgroundExecutionManagerStatics)
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP RequestAccessAsync(AccessOperation **o) override { *o = new Allowed; return S_OK; }
    STDMETHODIMP RequestAccessForApplicationAsync(HSTRING, AccessOperation **o) override { *o = new Allowed; return S_OK; }
    STDMETHODIMP RemoveAccess() override { return S_OK; }
    STDMETHODIMP RemoveAccessForApplication(HSTRING) override { return S_OK; }
    STDMETHODIMP GetAccessStatus(BG::BackgroundAccessStatus *s) override { *s = BG::BackgroundAccessStatus_AllowedSubjectToSystemPolicy; return S_OK; }
    STDMETHODIMP GetAccessStatusForApplication(HSTRING, BG::BackgroundAccessStatus *s) override { return GetAccessStatus(s); }
};

// ---- triggers and conditions ----
class Trigger final : public BG::IBackgroundTrigger, public BG::ISystemTrigger {
    LONG refs = 1;
    boolean once;
    BG::SystemTriggerType type;
public:
    Trigger(BG::SystemTriggerType t, boolean o) : once(o), type(t) {}
    INSPECTABLE(WIDE(NS "SystemTrigger"))
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(BG::IBackgroundTrigger)) *o = static_cast<BG::IBackgroundTrigger *>(this);
        else if (i == __uuidof(BG::ISystemTrigger) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<BG::ISystemTrigger *>(this);
        else return refuse("Trigger", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP get_OneShot(boolean *v) override { *v = once; return S_OK; }
    STDMETHODIMP get_TriggerType(BG::SystemTriggerType *v) override { *v = type; return S_OK; }
};
template <class I> class Timed final : public BG::IBackgroundTrigger, public I {  // ITimeTrigger and IMaintenanceTrigger are alike
    LONG refs = 1;
    UINT32 every;
    boolean once;
public:
    Timed(UINT32 e, boolean o) : every(e), once(o) {}
    INSPECTABLE(WIDE(NS "TimeTrigger"))
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(BG::IBackgroundTrigger)) *o = static_cast<BG::IBackgroundTrigger *>(this);
        else if (i == __uuidof(I) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<I *>(this);
        else return refuse("Timed", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP get_FreshnessTime(UINT32 *v) override { *v = every; return S_OK; }
    STDMETHODIMP get_OneShot(boolean *v) override { *v = once; return S_OK; }
};
class Condition final : public BG::IBackgroundCondition, public BG::ISystemCondition {
    LONG refs = 1;
    BG::SystemConditionType type;
public:
    explicit Condition(BG::SystemConditionType t) : type(t) {}
    INSPECTABLE(WIDE(NS "SystemCondition"))
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(BG::IBackgroundCondition)) *o = static_cast<BG::IBackgroundCondition *>(this);
        else if (i == __uuidof(BG::ISystemCondition) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<BG::ISystemCondition *>(this);
        else return refuse("Condition", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP get_ConditionType(BG::SystemConditionType *v) override { *v = type; return S_OK; }
};
class TriggerFactory final : public IActivationFactory, public BG::ISystemTriggerFactory {
    LONG refs = 1;
public:
    INSPECTABLE(WIDE(NS "SystemTrigger"))
    FACTORY("TriggerFactory", BG::ISystemTriggerFactory)
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP Create(BG::SystemTriggerType t, boolean once, BG::ISystemTrigger **o) override { *o = new Trigger(t, once); return S_OK; }
};
template <class F, class I> class TimedFactory final : public IActivationFactory, public F {
    LONG refs = 1;
public:
    INSPECTABLE(WIDE(NS "TimeTrigger"))
    FACTORY("TimedFactory", F)
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP Create(UINT32 every, boolean once, I **o) override { *o = new Timed<I>(every, once); return S_OK; }
};
class ConditionFactory final : public IActivationFactory, public BG::ISystemConditionFactory {
    LONG refs = 1;
public:
    INSPECTABLE(WIDE(NS "SystemCondition"))
    FACTORY("ConditionFactory", BG::ISystemConditionFactory)
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP Create(BG::SystemConditionType t, BG::ISystemCondition **o) override { *o = new Condition(t); return S_OK; }
};

// ---- tasks ----
class Task;
static SRWLOCK g_lock = SRWLOCK_INIT;
static Task *g_tasks[64];

class Task final : public BG::IBackgroundTaskRegistration, public BG::IBackgroundTaskRegistration2 {
    LONG refs = 1;
    HSTRING name = nullptr;
    BG::IBackgroundTrigger *trigger;
public:
    GUID id;
    Task(HSTRING n, BG::IBackgroundTrigger *t) : trigger(t) {
        WindowsDuplicateString(n, &name);
        if (t) t->AddRef();
        CoCreateGuid(&id);
    }
    ~Task() { WindowsDeleteString(name); if (trigger) trigger->Release(); }
    INSPECTABLE(WIDE(NS "BackgroundTaskRegistration"))
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(BG::IBackgroundTaskRegistration2)) *o = static_cast<BG::IBackgroundTaskRegistration2 *>(this);
        else if (i == __uuidof(BG::IBackgroundTaskRegistration) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<BG::IBackgroundTaskRegistration *>(this);
        else return refuse("Task", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP get_TaskId(GUID *v) override { *v = id; return S_OK; }
    STDMETHODIMP get_Name(HSTRING *v) override { return WindowsDuplicateString(name, v); }
    STDMETHODIMP add_Progress(BG::IBackgroundTaskProgressEventHandler *, EventRegistrationToken *t) override { t->value = 1; return S_OK; }
    STDMETHODIMP remove_Progress(EventRegistrationToken) override { return S_OK; }
    STDMETHODIMP add_Completed(BG::IBackgroundTaskCompletedEventHandler *, EventRegistrationToken *t) override { t->value = 1; return S_OK; }
    STDMETHODIMP remove_Completed(EventRegistrationToken) override { return S_OK; }
    STDMETHODIMP Unregister(boolean) override {
        bool mine = false;
        AcquireSRWLockExclusive(&g_lock);
        for (auto &t : g_tasks)
            if (t == this) t = nullptr, mine = true;
        ReleaseSRWLockExclusive(&g_lock);
        if (mine) Release();
        return S_OK;
    }
    STDMETHODIMP get_Trigger(BG::IBackgroundTrigger **v) override { *v = trigger; if (trigger) trigger->AddRef(); return S_OK; }
};

class Pair final : public TaskPair {
    LONG refs = 1;
    Task *task;
public:
    explicit Pair(Task *t) : task(t) { t->AddRef(); }
    ~Pair() { task->Release(); }
    INSPECTABLE(L"Windows.Foundation.Collections.IKeyValuePair`2<Guid, Windows.ApplicationModel.Background.IBackgroundTaskRegistration>")
    PLAIN("Pair", TaskPair)
    STDMETHODIMP get_Key(GUID *v) override { *v = task->id; return S_OK; }
    STDMETHODIMP get_Value(BG::IBackgroundTaskRegistration **v) override { *v = task; task->AddRef(); return S_OK; }
};
class Tasks final : public TaskMap, public TaskIterable {  // as they were when it was asked for
    LONG refs = 1;
public:
    Task *all[64];
    unsigned count = 0;
    Tasks() {
        AcquireSRWLockShared(&g_lock);
        for (Task *t : g_tasks)
            if (t) t->AddRef(), all[count++] = t;
        ReleaseSRWLockShared(&g_lock);
    }
    ~Tasks() { for (unsigned i = 0; i < count; i++) all[i]->Release(); }
    INSPECTABLE(L"Windows.Foundation.Collections.IMapView`2<Guid, Windows.ApplicationModel.Background.IBackgroundTaskRegistration>")
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(TaskIterable)) *o = static_cast<TaskIterable *>(this);
        else if (i == __uuidof(TaskMap) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<TaskMap *>(this);
        else return refuse("Tasks", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP Lookup(GUID key, BG::IBackgroundTaskRegistration **v) override {
        *v = nullptr;
        for (unsigned i = 0; i < count; i++)
            if (all[i]->id == key) return (*v = all[i])->AddRef(), S_OK;
        return E_BOUNDS;
    }
    STDMETHODIMP get_Size(unsigned *n) override { *n = count; return S_OK; }
    STDMETHODIMP HasKey(GUID key, boolean *v) override {
        *v = false;
        for (unsigned i = 0; i < count; i++) if (all[i]->id == key) *v = true;
        return S_OK;
    }
    STDMETHODIMP Split(TaskMap **a, TaskMap **b) override { *a = *b = nullptr; return S_OK; }
    STDMETHODIMP First(TaskIterator **i) override;
};
class Walk final : public TaskIterator {
    LONG refs = 1;
    Tasks *of;
    unsigned at = 0;
public:
    explicit Walk(Tasks *t) : of(t) { static_cast<TaskMap *>(t)->AddRef(); }
    ~Walk() { static_cast<TaskMap *>(of)->Release(); }
    INSPECTABLE(L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<Guid, Windows.ApplicationModel.Background.IBackgroundTaskRegistration>>")
    PLAIN("Walk", TaskIterator)
    STDMETHODIMP get_Current(TaskPair **v) override { *v = nullptr; if (at >= of->count) return E_BOUNDS; *v = new Pair(of->all[at]); return S_OK; }
    STDMETHODIMP get_HasCurrent(boolean *v) override { *v = at < of->count; return S_OK; }
    STDMETHODIMP MoveNext(boolean *v) override { if (at < of->count) at++; *v = at < of->count; return S_OK; }
    STDMETHODIMP GetMany(unsigned n, TaskPair **v, unsigned *got) override { for (*got = 0; *got < n && at < of->count; at++) v[(*got)++] = new Pair(of->all[at]); return S_OK; }
};
STDMETHODIMP Tasks::First(TaskIterator **i) { *i = new Walk(this); return S_OK; }

class Registrations final : public IActivationFactory, public BG::IBackgroundTaskRegistrationStatics {
    LONG refs = 1;
public:
    INSPECTABLE(WIDE(NS "BackgroundTaskRegistration"))
    FACTORY("Registrations", BG::IBackgroundTaskRegistrationStatics)
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = nullptr; return E_NOTIMPL; }
    STDMETHODIMP get_AllTasks(TaskMap **t) override { *t = new Tasks; return S_OK; }
};

class Builder final : public BG::IBackgroundTaskBuilder, public BG::IBackgroundTaskBuilder2, public BG::IBackgroundTaskBuilder3, public BG::IBackgroundTaskBuilder4 {
    LONG refs = 1;
    HSTRING entry = nullptr, name = nullptr;
    BG::IBackgroundTrigger *trigger = nullptr;
    boolean cancel = false, network = false;
    static HRESULT put(HSTRING *s, HSTRING v) { WindowsDeleteString(*s); return WindowsDuplicateString(v, s); }
public:
    ~Builder() { WindowsDeleteString(entry); WindowsDeleteString(name); if (trigger) trigger->Release(); }
    INSPECTABLE(WIDE(NS "BackgroundTaskBuilder"))
    STDMETHODIMP QueryInterface(REFIID i, void **o) override {
        *o = nullptr;
        if (i == __uuidof(BG::IBackgroundTaskBuilder2)) *o = static_cast<BG::IBackgroundTaskBuilder2 *>(this);
        else if (i == __uuidof(BG::IBackgroundTaskBuilder3)) *o = static_cast<BG::IBackgroundTaskBuilder3 *>(this);
        else if (i == __uuidof(BG::IBackgroundTaskBuilder4)) *o = static_cast<BG::IBackgroundTaskBuilder4 *>(this);
        else if (i == __uuidof(BG::IBackgroundTaskBuilder) || i == __uuidof(IInspectable) || i == __uuidof(IUnknown) || i == __uuidof(IAgileObject)) *o = static_cast<BG::IBackgroundTaskBuilder *>(this);
        else return refuse("Builder", i);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP put_TaskEntryPoint(HSTRING v) override { return put(&entry, v); }
    STDMETHODIMP get_TaskEntryPoint(HSTRING *v) override { return WindowsDuplicateString(entry, v); }
    STDMETHODIMP SetTrigger(BG::IBackgroundTrigger *t) override { if (t) t->AddRef(); if (trigger) trigger->Release(); trigger = t; return S_OK; }
    STDMETHODIMP AddCondition(BG::IBackgroundCondition *) override { return S_OK; }
    STDMETHODIMP put_Name(HSTRING v) override { return put(&name, v); }
    STDMETHODIMP get_Name(HSTRING *v) override { return WindowsDuplicateString(name, v); }
    STDMETHODIMP Register(BG::IBackgroundTaskRegistration **o) override {
        Task *t = new Task(name, trigger);
        AcquireSRWLockExclusive(&g_lock);
        for (auto &x : g_tasks)
            if (!x) { (x = t)->AddRef(); break; }
        ReleaseSRWLockExclusive(&g_lock);
        *o = t;
        return S_OK;
    }
    STDMETHODIMP put_CancelOnConditionLoss(boolean v) override { cancel = v; return S_OK; }
    STDMETHODIMP get_CancelOnConditionLoss(boolean *v) override { *v = cancel; return S_OK; }
    STDMETHODIMP put_IsNetworkRequested(boolean v) override { network = v; return S_OK; }
    STDMETHODIMP get_IsNetworkRequested(boolean *v) override { *v = network; return S_OK; }
    STDMETHODIMP get_TaskGroup(BG::IBackgroundTaskRegistrationGroup **v) override { *v = nullptr; return S_OK; }
    STDMETHODIMP put_TaskGroup(BG::IBackgroundTaskRegistrationGroup *) override { return S_OK; }
};
class BuilderFactory final : public IActivationFactory {
    LONG refs = 1;
public:
    INSPECTABLE(WIDE(NS "BackgroundTaskBuilder"))
    PLAIN("BuilderFactory", IActivationFactory)
    STDMETHODIMP ActivateInstance(IInspectable **o) override { *o = static_cast<BG::IBackgroundTaskBuilder *>(new Builder); return S_OK; }
};

IActivationFactory *newBackgroundFactory(LPCWSTR n) {  // n: without the namespace
    if (!lstrcmpW(n, L"BackgroundExecutionManager")) return new Execution;
    if (!lstrcmpW(n, L"BackgroundTaskBuilder")) return new BuilderFactory;
    if (!lstrcmpW(n, L"BackgroundTaskRegistration")) return new Registrations;
    if (!lstrcmpW(n, L"SystemTrigger")) return new TriggerFactory;
    if (!lstrcmpW(n, L"SystemCondition")) return new ConditionFactory;
    if (!lstrcmpW(n, L"TimeTrigger")) return new TimedFactory<BG::ITimeTriggerFactory, BG::ITimeTrigger>;
    if (!lstrcmpW(n, L"MaintenanceTrigger")) return new TimedFactory<BG::IMaintenanceTriggerFactory, BG::IMaintenanceTrigger>;
    return nullptr;
}
