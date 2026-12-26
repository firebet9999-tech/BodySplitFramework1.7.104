#pragma once

// [v49h27] Non-owning pointer to an actor's 3D ROOT (user 12/10 22:51, B).
//
// hdtSMP64 keeps a skeleton entry for every actor 3D it saw (ActorManager::Skeleton: NiPointer<NiNode> skeleton = the actor's 3D
// root, NiPointer<TESObjectREFR> skeletonOwner) and lets it go only when nobody else holds the root:
//   ActorManager::setSkeletonsActive: erase_if(m_skeletons, i.skeleton->_refCount == 1)   (hdtSMP64 src/ActorManager.cpp:486)
// Every NiPointer this mod kept on a root therefore kept hdtSMP's entry - and with it its NiPointer to the actor - alive after the
// game had unloaded / deleted the actor. When the entry finally went, the actor's last reference went with it and its destructor
// ran on a deleted, cell-less actor (crash logs 2026-12-04 01:09, 12-06 11:53, 12-07 09:33, 12-09 17:43, 12-10 04:29 UTC: hdtSMP
// setSkeletonsActive -> ~Skeleton -> SkyrimSE 39212 / 36196 / 36197 / 19100 / 19154 'jmp [rax+0xE8]' on an FF actor flagged kDeleted).
// v46b let go of these holds at kPreLoadGame only; a door / fast-travel load or a corpse clean-up kept them.
//
// A root is now only REMEMBERED (identity) - every place that reads it first checks that it is still the actor's live 3D (it already
// did: "alive = Get3D() == root"). While a half is on screen the game itself holds its 3D, so nothing changes there.
namespace BSF
{
	template <class T>
	class WeakNi
	{
	public:
		WeakNi() = default;
		WeakNi(T* a_p) : _p(a_p) {}
		template <class U>
		WeakNi(const RE::NiPointer<U>& a_p) : _p(a_p.get())
		{}
		WeakNi& operator=(T* a_p)
		{
			_p = a_p;
			return *this;
		}
		template <class U>
		WeakNi& operator=(const RE::NiPointer<U>& a_p)
		{
			_p = a_p.get();
			return *this;
		}
		[[nodiscard]] T* get() const noexcept { return _p; }
		void reset(T* a_p = nullptr) noexcept { _p = a_p; }
		T* operator->() const noexcept { return _p; }
		T& operator*() const noexcept { return *_p; }
		explicit operator bool() const noexcept { return _p != nullptr; }

	private:
		T* _p{ nullptr };
	};
}
