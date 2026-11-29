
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
// Simple example which uses an MCPLG4InputMgr to shoot particles from an     //
// MCPL file into a large empty box, and enabling verbose tracking output to  //
// get resulting particles printed.                                           //
//                                                                            //
// The run manager is multi-threaded by default (the number of threads can be //
// set with the environment variable G4FORCENUMBEROFTHREADS). The generators  //
// of all threads share the reading of the file, and event number k uses the  //
// k-th particle of the file, so each particle is used exactly once.          //
//                                                                            //
// Written by Thomas Kittelmann, 2016.                                        //
//                                                                            //
////////////////////////////////////////////////////////////////////////////////

#include "MCPLGeant4/MCPLG4InputMgr.hh"
#include "G4Box.hh"
#include "G4NistManager.hh"
#include "G4PVPlacement.hh"
#include "G4PhysListFactory.hh"
#include "G4RunManagerFactory.hh"
#include "G4SystemOfUnits.hh"
#include "G4UImanager.hh"
#include "G4VUserActionInitialization.hh"
#include "G4VUserDetectorConstruction.hh"
#include "Randomize.hh"
#include <memory>

class MyGeo : public G4VUserDetectorConstruction {
public:
  G4VPhysicalVolume* Construct() override
  {
    auto mat_vacuum = G4NistManager::Instance()->FindOrBuildMaterial("G4_Galactic");
    auto world_log = new G4LogicalVolume( new G4Box("World",1*km,1*km,1*km),
                                          mat_vacuum, "World" );
    return new G4PVPlacement( nullptr, G4ThreeVector(), world_log, "World",
                              nullptr, false, 0 );
  }
};

//The user actions, created for each thread in multi-threaded runs:
class MyActions : public G4VUserActionInitialization {
public:
  MyActions( const MCPLG4InputMgr& inputMgr ) : m_inputMgr(inputMgr) {}
  void Build() const override
  {
    SetUserAction( m_inputMgr.CreateGenerator() );
  }
private:
  const MCPLG4InputMgr& m_inputMgr;
};

int main( int argc, char** argv ) {
  if (argc!=2) {
    G4cout << "Please specify exactly one MCPL file to use for event generation." << G4endl;
    return 1;
  }
  G4Random::setTheSeed(123456);//set seed for better reproducibility (in
                               //case of unstable particles in the input).

  //The input file, and how its particles are used (here with all settings
  //at their defaults):
  MCPLG4InputMgr inputMgr( argv[1] );
  // inputMgr.SetParticleRange( ... ); //optionally use only a range of the file
  // inputMgr.SetFilter( ... );        //optionally ignore some particles
  // inputMgr.SetModifier( ... );      //optionally change the particles

  std::unique_ptr<G4RunManager> rm( G4RunManagerFactory::CreateRunManager() );
  rm->SetUserInitialization(new MyGeo);
  rm->SetUserInitialization(G4PhysListFactory().GetReferencePhysList("QGSP_BERT"));
  rm->SetUserInitialization(new MyActions(inputMgr));
  rm->Initialize();
  if ( G4UImanager::GetUIpointer()->ApplyCommand("/tracking/verbose 1") != fCommandSucceeded ) {
    G4cout << "Problems executing \"/tracking/verbose 1\". Aborting."<<G4endl;
    return 1;
  }
  //One event for each particle of the file which is used:
  rm->BeamOn( inputMgr.NumberOfEvents() );
  return 0;
}
