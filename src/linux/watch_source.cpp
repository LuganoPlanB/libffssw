#include "watch_source.h"
#include <array>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <unistd.h>
#include <algorithm>
#include "codec.h"
namespace ffssw::linux_fs {
struct WatchRootFd { int fd; ~WatchRootFd(){ if(fd >= 0) ::close(fd); } };
class WatchSource final : public Source {
    WatchRootFd root_;
    const std::optional<CheckpointRoot> binding_;
    WalkOptions options_;
    std::function<void()> before_stage_;
    WatchSession session_;
    std::uint64_t identity_, lifetime_epoch_;
    std::uint64_t revision_{};
    DeltaTree committed_;
    SourceToken installed_;
    struct Pending { DeltaTree tree; SourceToken token; };
    std::unique_ptr<Pending> pending_;
    std::uint64_t stream_epoch_{};
    bool covered_{}, force_{true}, gap_{};
    std::uint64_t recovery_revision_{};

    std::expected<WatchHints, ffssw_status> observe() {
        if (!covered_) return WatchHints{{},true};
        auto hints = session_.observe(stream_epoch_);
        if (!hints) { gap_ = true; covered_ = false; recovery_revision_ = 0;
        }
        return hints;
    }
    std::expected<SourceSnapshot, ffssw_status> stage(DeltaTree tree,
        SourceSnapshot candidate, bool rebuild) {
        if (revision_ == std::numeric_limits<std::uint64_t>::max())
            return std::unexpected(FFSSW_INTERNAL_ERROR);
        std::array<std::uint64_t,3> fields{identity_, lifetime_epoch_, revision_ + 1};
        if (before_stage_) before_stage_();
        candidate.token.resize(sizeof(fields));
        std::memcpy(candidate.token.data(), fields.data(), sizeof(fields));
        auto namespaces = tree.checkpoint_namespaces();
        candidate.token.insert(candidate.token.end(),namespaces.begin(),namespaces.end());
        auto next = std::make_unique<Pending>(Pending{std::move(tree),candidate.token});
        pending_ = std::move(next);
        ++revision_; // only completed candidate stages consume a revision
        if (rebuild && gap_ && !recovery_revision_) recovery_revision_ = revision_;
        return candidate;
    }
    std::expected<SourceSnapshot, ffssw_status> full(ScanCancellation cancel, bool rebuild) {
        // Once any full attempt consumes hints, old staged caches cannot be
        // confirmed, even if copying options fails before stream reset.
        pending_.reset(); force_ = true;
        // Drain before resetting a covered stream: an overflow must not be
        // hidden by retry-driven reconciliation or a cancelled rebuild.
        if (covered_) { auto hints = observe(); if (!hints && !rebuild) return std::unexpected(hints.error()); }
        // Resetting the stream supersedes every staged cache even if later
        // scanning/token allocation fails. An old receipt may still identify
        // the installed snapshot, but can no longer confirm watch coverage.
        auto scan_options = options_; // may throw while the old stream is still observable
        covered_ = false; force_ = true;
        DeltaTree tree;
        auto result = session_.scan(root_.fd, cancel, std::move(scan_options), 4, &tree);
        if (!result) {
            if (result.error() == FFSSW_REBUILD_REQUIRED) { gap_ = true; recovery_revision_ = 0; }
            return std::unexpected(result.error());
        }
        covered_ = result->covered; stream_epoch_ = result->epoch;
        return stage(std::move(tree), std::move(result->candidate), rebuild);
    }
public:
    std::optional<CheckpointRoot> root_binding() const { return binding_; }
    WatchSource(int root, WalkOptions options, std::unique_ptr<WatchEvents> events,
        WatchTopology topology, std::uint64_t identity, std::uint64_t lifetime_epoch, std::function<void()> before_stage)
        : root_{root}, binding_(checkpoint_root(root)), options_(std::move(options)), before_stage_(std::move(before_stage)), session_(std::move(events),std::move(topology)), identity_(identity), lifetime_epoch_(lifetime_epoch) {}
    SourceCapabilities capabilities() const noexcept override { return {true,binding_.has_value()}; }
    std::optional<CheckpointRoot> binding(const SourceToken& token) const {
        std::array<std::uint64_t,3> receipt{};
        if (token.size() < sizeof(receipt)) return {};
        std::memcpy(receipt.data(), token.data(), sizeof(receipt));
        if (receipt[0] != identity_ || receipt[1] != lifetime_epoch_ || !receipt[2]) return {};
        return binding_;
    }
    std::expected<SourceSnapshot, ffssw_status> scan(ScanCancellation cancel) override {
        try { return full(cancel,true); }
        catch(const std::bad_alloc&) { force_=true; return std::unexpected(FFSSW_OUT_OF_MEMORY); }
        catch(...) { force_=true; return std::unexpected(FFSSW_INTERNAL_ERROR); }
    }
    std::expected<SourceChanges, ffssw_status> changes(const SourceSnapshot& before, ScanCancellation cancel) override {
        try {
            if (!before.snapshot || before.token.empty()) return std::unexpected(FFSSW_REBUILD_REQUIRED);
            std::array<std::uint64_t,3> receipt{};
            if (before.token.size() < sizeof(receipt)) return std::unexpected(FFSSW_REBUILD_REQUIRED);
            std::memcpy(receipt.data(),before.token.data(),sizeof(receipt));
            if (receipt[0] != identity_ || receipt[1] != lifetime_epoch_ || !receipt[2] || receipt[2] > revision_)
                return std::unexpected(FFSSW_REBUILD_REQUIRED);
            // While gap is latched, only rebuilds can emit candidates. This
            // bounded threshold recognizes an installed recovery even after
            // later unconfirmed rebuild candidates replaced the staged cache.
            if (gap_ && recovery_revision_ && receipt[2] >= recovery_revision_) gap_ = false;
            if (pending_ && before.token == pending_->token) {
                committed_ = std::move(pending_->tree);
                installed_ = std::move(pending_->token);
                pending_.reset(); force_ = false;
            } else if (pending_) {
                // Publication was cancelled after return. Watch registrations
                // may already differ; reconcile rather than adopt that cache.
                pending_.reset(); force_ = true;
            }
            if (before.token != installed_) {
                // Repeated rebuild returns can occur without a changes call to
                // acknowledge them. Recognize any emitted receipt, but reuse no
                // cache unless its exact pending token was confirmed above.
                installed_ = before.token; force_ = true;
            }
            if (gap_) return std::unexpected(FFSSW_REBUILD_REQUIRED);
            force_ = force_ || !covered_;
            if (force_) {
                auto candidate = full(cancel,false);
                if (!candidate) return std::unexpected(candidate.error());
                return SourceChanges{before.token,std::move(*candidate)};
            }
            // Failures after consuming events leave force_ set. Retry drains
            // the old stream for gaps, then scans from scratch.
            force_ = true;
            auto hints = observe();
            if (!hints) return std::unexpected(hints.error());
            DeltaTree tree = committed_;
            bool registered = true;
            auto options = options_;
            options.directory = [&](int fd,const DirectoryInfo& info,bool transition) {
                if (!session_.add_directory(fd)) registered = false;
                if (options_.directory) options_.directory(fd,info,transition);
            };
            auto candidate = tree.reconcile(root_.fd,*hints,cancel,std::move(options));
            if (!candidate) return std::unexpected(candidate.error());
            if (!registered || candidate->skipped || hints->reconcile) {
                auto result = full(cancel,false);
                if (!result) return std::unexpected(result.error());
                return SourceChanges{before.token,std::move(*result)};
            }
            auto staged = stage(std::move(tree),std::move(*candidate),false);
            if (!staged) return std::unexpected(staged.error());
            return SourceChanges{before.token,std::move(*staged)};
        } catch(const std::bad_alloc&) { force_=true; return std::unexpected(FFSSW_OUT_OF_MEMORY); }
          catch(...) { force_=true; return std::unexpected(FFSSW_INTERNAL_ERROR); }
    }
    std::expected<SourceSnapshot,ffssw_status> restore(cache::Checkpoint saved,
        ScanCancellation cancel) {
        if (!binding_ || saved.skipped || saved.token.size()<=72)
            return std::unexpected(FFSSW_STALE);
        auto namespaces=decode_namespaces(std::span(saved.token).subspan(72));
        if (!namespaces) return std::unexpected(FFSSW_STALE);
        for(const auto& n:*namespaces) if(n.flags&4) return std::unexpected(FFSSW_STALE);
        auto snapshot=std::make_shared<const Snapshot>(std::move(saved.snapshot));
        // Sort only occurrence IDs for parent/name lookup. This is validation
        // work; no name arena, catalogue or query ordering is reconstructed.
        std::vector<EntryId> lookup(snapshot->ordered_ids().begin(),snapshot->ordered_ids().end());
        std::sort(lookup.begin(),lookup.end(),[&](EntryId a,EntryId b) {
            const auto& x=snapshot->entries()[a]; const auto& y=snapshot->entries()[b];
            return x.parent==y.parent ? snapshot->name(a)<snapshot->name(b) : x.parent<y.parent;
        });
        WatchSession::ScanOperation validate = [&](WalkOptions options) -> std::expected<SourceSnapshot,ffssw_status> {
            std::vector<bool> seen(snapshot->entries().size());
            std::size_t count{};
            auto directory=options.directory;
            bool boundary_known=true;
            options.directory=[&](int fd,const DirectoryInfo& info,bool transition) {
                if (!info.mount_id || !info.filesystem_type) boundary_known=false;
                if (directory) directory(fd,info,transition);
            };
            options.reuse={}; // restore always reads every accessible listing
            WalkVisitor visitor=[&](size_t parent,std::string_view raw,const struct stat& st,
                const DirectoryInfo& info,std::uint64_t) -> std::expected<size_t,ffssw_status> {
                if(cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
                auto name=linux_names::decode(raw); if(!name) return std::unexpected(FFSSW_STALE);
                auto pos=std::lower_bound(lookup.begin(),lookup.end(),std::pair{parent,std::u16string_view(*name)},
                    [&](EntryId id,const auto& key) { const auto& e=snapshot->entries()[id];
                        return e.parent==key.first ? snapshot->name(id)<key.second : e.parent<key.first; });
                if(pos==lookup.end()) return std::unexpected(FFSSW_STALE);
                auto id=*pos; const auto& entry=snapshot->entries()[id];
                auto current=checkpoint_namespace(st,info);
                if(entry.parent!=parent || snapshot->name(id)!=*name || seen[id] ||
                    entry.kind!=(S_ISDIR(st.st_mode)?EntryKind::directory:EntryKind::file) ||
                    entry.identity.low!=static_cast<std::uint64_t>(st.st_ino) ||
                    !entry.identity.high || entry.identity.high>namespaces->size() ||
                    current.flags&4 || current!=(*namespaces)[entry.identity.high-1])
                    return std::unexpected(FFSSW_STALE);
                seen[id]=true; ++count; return id;
            };
            auto skipped=walk(root_.fd,visitor,cancel,std::move(options));
            if(!skipped) return std::unexpected(skipped.error());
            if(*skipped || !boundary_known || count!=lookup.size()) return std::unexpected(FFSSW_STALE);
            return SourceSnapshot{snapshot,0,{}};
        };
        auto result=session_.scan(root_.fd,cancel,options_,4,nullptr,&validate);
        if(!result) return std::unexpected(result.error());
        if(cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
        covered_=result->covered; stream_epoch_=result->epoch; force_=true;
        std::array<std::uint64_t,3> fields{identity_,lifetime_epoch_,++revision_};
        result->candidate.token.resize(sizeof(fields));
        std::memcpy(result->candidate.token.data(),fields.data(),sizeof(fields));
        auto table=encode_namespaces(*namespaces);
        result->candidate.token.insert(result->candidate.token.end(),table.begin(),table.end());
        installed_=result->candidate.token;
        return std::move(result->candidate);
    }
};
std::expected<RestoredIndex,ffssw_status> restore_live_index(int borrowed_root,
    std::u16string_view path,ScanCancellation cancel,RestoreCounters* counters,
    WalkOptions options,std::unique_ptr<WatchEvents> events) {
    try {
        auto measured=counters ? std::make_shared<RestoreCounters>() : std::shared_ptr<RestoreCounters>{};
        struct Export { RestoreCounters* out; std::shared_ptr<RestoreCounters> measured;
            ~Export() { if(out) *out=*measured; } } export_counts{counters,measured};
        if(measured) {
            auto listing=options.listing;
            options.listing=[=](int fd) { ++measured->directory_reads; if(listing) listing(fd); };
            auto catalogue=options.catalogue;
            options.catalogue=[=] { ++measured->catalogue_builds; if(catalogue) catalogue(); };
        }
        // Pin before callbacks and cache reads: the caller may close/reuse fd.
        auto created=make_watch_source(borrowed_root,std::move(options),std::move(events));
        if(!created) return std::unexpected(created.error());
        auto source=std::move(*created);
        if(cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
        auto bytes=read_cache_file(path);
        if(!bytes && bytes.error()==CacheReadError::unsafe_location) return std::unexpected(FFSSW_ACCESS_DENIED);
        if(!bytes && bytes.error()==CacheReadError::io) return std::unexpected(FFSSW_IO_ERROR);
        auto* live=static_cast<WatchSource*>(source.get());
        auto root=live->root_binding();
        auto decoded=bytes && root ? decode_checkpoint(*bytes,*root) : std::unexpected(cache::Error::invalid);
        bytes=std::unexpected(CacheReadError::missing); // release input before validation/cold scan
        if(cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
        bool rebuilt=true;
        std::expected<SourceSnapshot,ffssw_status> candidate=std::unexpected(FFSSW_STALE);
        if(decoded) candidate=live->restore(std::move(*decoded),cancel);
        if(candidate) rebuilt=false;
        else {
            if(candidate.error()==FFSSW_CANCELLED || candidate.error()==FFSSW_OUT_OF_MEMORY)
                return std::unexpected(candidate.error());
            candidate=source->scan(cancel);
        }
        if(!candidate) return std::unexpected(candidate.error());
        auto index=std::make_unique<ffssw_index>(std::move(candidate->snapshot));
        index->token=std::move(candidate->token); index->generation={candidate->skipped,0,FFSSW_GENERATION_FRESH};
        index->source=std::move(source);
        if(cancel.requested()) return std::unexpected(FFSSW_CANCELLED);
        if(measured && !rebuilt) ++measured->cache_hits;
        return RestoredIndex{std::move(index),rebuilt};
    } catch(const std::bad_alloc&) { return std::unexpected(FFSSW_OUT_OF_MEMORY); }
      catch(...) { return std::unexpected(FFSSW_INTERNAL_ERROR); }
}
std::optional<CheckpointRoot> checkpoint_binding(const Source& source, const SourceToken& token) {
    const auto* live = dynamic_cast<const WatchSource*>(&source);
    return live ? live->binding(token) : std::nullopt;
}
std::expected<std::unique_ptr<Source>, ffssw_status> make_watch_source(int root,
    WalkOptions options, std::unique_ptr<WatchEvents> events, WatchTopology topology, std::function<void()> before_stage) {
    try {
        int fd; do { fd=::fcntl(root,F_DUPFD_CLOEXEC,0); } while(fd<0 && errno==EINTR);
        if(fd<0) return std::unexpected(errno == EBADF ? FFSSW_INVALID_ARGUMENT :
            errno == ENOMEM ? FFSSW_OUT_OF_MEMORY : FFSSW_IO_ERROR);
        WatchRootFd guard{fd};
        struct stat st{};
        int result;do {result=::fstat(fd,&st);}while(result<0 && errno==EINTR);
        if(result<0) return std::unexpected(errno==ENOMEM ? FFSSW_OUT_OF_MEMORY : FFSSW_IO_ERROR);
        if(!S_ISDIR(st.st_mode)) return std::unexpected(FFSSW_INVALID_ARGUMENT);
        auto identity=allocate_scan_scope(); if(!identity) return std::unexpected(identity.error());
        auto lifetime_epoch=allocate_scan_scope(); if(!lifetime_epoch) return std::unexpected(lifetime_epoch.error());
        auto source=std::make_unique<WatchSource>(fd,std::move(options),std::move(events),std::move(topology),*identity,*lifetime_epoch,std::move(before_stage));
        guard.fd=-1; return source;
    } catch(const std::bad_alloc&) { return std::unexpected(FFSSW_OUT_OF_MEMORY); }
      catch(...) { return std::unexpected(FFSSW_INTERNAL_ERROR); }
}
}
