
////////////////////////////////////////////////////////////////////////////////
//                                                                            //
//  This file is part of MCPL (see https://mctools.github.io/mcpl/)           //
//                                                                            //
//  Copyright 2015-2025 MCPL developers.                                      //
//                                                                            //
//  Licensed under the Apache License, Version 2.0 (the "License");           //
//  you may not use this file except in compliance with the License.          //
//  You may obtain a copy of the License at                                   //
//                                                                            //
//      http://www.apache.org/licenses/LICENSE-2.0                            //
//                                                                            //
//  Unless required by applicable law or agreed to in writing, software       //
//  distributed under the License is distributed on an "AS IS" BASIS,         //
//  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.  //
//  See the License for the specific language governing permissions and       //
//  limitations under the License.                                            //
//                                                                            //
////////////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////////////
//                                                                            //
// This class implements a sensitive detector which when attached to one or   //
// more logical volumes in the active geometry, cause the state (at the       //
// point of entry) of any simulated particle entering those volumes to be     //
// stored in an output MPCL file, whose name must be provided in the          //
// constructor of the class. Furthermore, in the default implementation, the  //
// particles are then "killed", to avoid potential double-counting issues,    //
// as are any particle created inside the volume.                             //
//                                                                            //
// Thus, attaching the G4MCPLWriter to a volume, in a sense makes it act      //
// like a black hole, sucking any particle entering it into the output MCPL   //
// file, rather than letting them continue simulation.                        //
//                                                                            //
// If desired, this exact behaviour can be modified in a derived class by     //
// overriding the ProcessHits method and using the StorePreStep(..),          //
// StorePostStep(..) and Kill(..) protected methods inside as                 //
// needed. Likewise, custom 32 bit user flags can be calculated for captured  //
// particles and stored in the output file, by overriding the UserFlags and   //
// UserFlagsDescription methods.                                              //
//                                                                            //
// Written by Thomas Kittelmann, 2016-2017.                                   //
//                                                                            //
////////////////////////////////////////////////////////////////////////////////

#ifndef MCPL_G4MCPLWriter_hh
#define MCPL_G4MCPLWriter_hh

#include "G4VSensitiveDetector.hh"
#include "G4Track.hh"
#include "mcplcpp.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class G4MCPLWriter : public G4VSensitiveDetector
{
  public:

    //The constructor needs the name of the output MCPL file, and optionally the
    //name argument to be passed to the G4VSensitiveDetector constructor. The
    //file is a .mcpl file, or a compressed .mcpl.gz file if the name ends in
    //.mcpl.gz. If either the .mcpl or the .mcpl.gz file of that name already
    //exists, the constructor ends with an error.
    //
    //In multi-threaded runs (with a G4MTRunManager or G4TaskRunManager), the
    //writer is created in ConstructSDandField as usual. The writer of each
    //worker thread then writes its own part file (named like the output file,
    //with ".partN" added before ".mcpl", N being the number of the thread),
    //and the writer of the master thread merges them into the output file and
    //deletes them when the run manager is deleted (with the particles of one
    //thread after the other). The constructor of the master thread's writer
    //ends with an error if any of the part files already exists:
    G4MCPLWriter( const G4String& outputFile,
                  const G4String& name = "G4MCPLWriter" );

    //Destructor closes the output file (the run manager deletes the writer
    //when it is deleted itself):
    virtual ~G4MCPLWriter();

    //One or more calls to the following methods can be used to add comments or
    //data into the MCPL header, or to enable double-precision or polarisation
    //info in the information of stored particles. They must be called *before*
    //the first particle is stored in the file:
    void AddComment( const G4String& );
    void AddData( const G4String& dataKey, size_t dataLength, const char* data );
    void EnableDoublePrecision();
    void EnablePolarisation();
    void EnableUniversalWeight(G4double);

    //The default ProcessHits simply "consumes" all particles entering the
    //volume, in the sense that we store their state at pre-step as a particle
    //in the MCPL file and then we "kill" it, telling Geant4 to halt further
    //simulation of the particle. If different behaviour is desired, simply
    //override ProcessHits in a derived class (consider in that case to call
    //addComments(..)  from your derived constructor, to add a comment
    //describing the new behaviour):
    virtual G4bool ProcessHits(G4Step * step,G4TouchableHistory*);

    //Called by Geant4 at the start of each event. It adds the weights of the
    //primary particles of the event to stat:sum:initial_geant4_weights, and
    //then calls InitializeEvent, which derived classes can override instead:
    void Initialize(G4HCofThisEvent*) final;
    virtual void InitializeEvent(G4HCofThisEvent*) {}

    //If desired, custom flags in the form of a 32bit integer can be stored in
    //the mcpl output along with each particle. To do so, override the next two
    //methods to calculate the custom user flags for each step plus a general
    //comment describing those flags:
    virtual G4String UserFlagsDescription() const { return ""; }
    virtual uint32_t UserFlags(const G4Step*) const { return 0; }

  protected:
    //Methods that can be used inside ProcessHits to store particles into the
    //MCPL file and/or kill the track:
    void StorePreStep(const G4Step * step) { Store(step,step->GetPreStepPoint()); }
    void StorePostStep(const G4Step * step) { Store(step,step->GetPostStepPoint()); }
    void Kill(G4Step * step) { step->GetTrack()->SetTrackStatus(fStopAndKill); }

  private:
    G4MCPLWriter& operator=(const G4MCPLWriter&);
    G4MCPLWriter(const G4MCPLWriter&);
    void Store(const G4Step *, const G4StepPoint *);
    void DecideUserFlags();
    class StateObserver;
    friend class StateObserver;
    StateObserver * m_observer = nullptr;
    std::unique_ptr<mcpl::MCPLOutFile> m_out;//(none for the master thread)
    enum class Mode { Single, Master, Worker };
    Mode m_mode = Mode::Single;//(master and worker threads in multi-threaded runs)
    std::string m_filename;//the .mcpl file (compressed afterwards if m_gzip)
    std::vector<std::string> m_partnames;//part files merged by the master thread
    bool m_store_polarisation = false;
    bool m_store_userflags = false;
    bool m_gzip = false;
    bool m_userflags_decided = false;
    std::uint64_t m_nevts = 0;//events seen by Initialize
    std::uint64_t m_nevts_geant4 = 0;//events of the ended runs, from Geant4
    double m_sumweights = 0.0;
    bool m_checked_at_quit = false;
    bool m_registered_at_quit = false;
    bool m_active_at_quit = false;
};

#endif
