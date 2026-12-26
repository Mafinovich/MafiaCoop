#pragma once

#include "module.h"

// The police go after every player. They run on the host, whose engine keeps a record per watched human and handles
// all of them alike, but opens one for its own player only. Here every puppet gets one: the engine sees what a puppet
// does as its owner's crimes (shots, the weapon in hand, stolen cars, speed, crashes, hits). What it does for its own
// player only is done here for the others: whether the police know where they are, reinforcements, the wanted time.
// A client's own engine watches nobody; the client shows what the host's police think of it, and an arrest made on
// the host ends that player's game, not the host's.
namespace coop::police
{
    extern const Module kModule;

    // Host: the human is about to be deleted; whoever chases it stops, its record goes
    void Forget(void* human);

    bool PuppetInScene(const void* human);  // host: an arrest or a fine is being played with this puppet

    // Host, the chat's commands. False: this ride has no police, or an arrest is being played with the human
    bool Want(void* human);    // they are after this human, whatever they did
    bool Pardon(void* human);  // they forget all of it, fines included, and whoever chased the human stops

    // Our player starts afresh (respawn): nobody is after them for what they did, here or, on a client, by the host's word
    void StartAfresh();
    bool SceneIsOn();  // our own police play an arrest or a fine with our player

    // Host, dev: the police want this human, whatever they did (again: no longer). True: they do now
    bool ToggleWanted(void* human);
    void LogWanted();  // dev: what they think of every player (a client: of us)
}
