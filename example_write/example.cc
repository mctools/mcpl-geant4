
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
// Simple example of simulating a 10 GeV proton impinging on a box of lead    //
// and using a detector volume on the backside to capture all particles       //
// reaching it and store them in an MCPL file.                                //
//                                                                            //
// The run manager is multi-threaded by default (the number of threads can be //
// set with the environment variable G4FORCENUMBEROFTHREADS). Each thread     //
// then writes its own part of the output, and the parts are merged into the  //
// output file when the run manager is deleted.                               //
//                                                                            //
// Written by Thomas Kittelmann, 2016.                                        //
//                                                                            //
////////////////////////////////////////////////////////////////////////////////

#include "MCPLGeant4/G4MCPLWriter.hh"
#include "G4Box.hh"
#include "G4NistManager.hh"
#include "G4PVPlacement.hh"
#include "G4ParticleGun.hh"
#include "G4ParticleTable.hh"
#include "G4PhysListFactory.hh"
#include "G4RunManagerFactory.hh"
#include "G4SDManager.hh"
#include "G4SystemOfUnits.hh"
#include "G4VUserActionInitialization.hh"
#include "G4VUserDetectorConstruction.hh"
#include "G4VUserPrimaryGeneratorAction.hh"
#include "Randomize.hh"
#include <memory>

class MyGeo : public G4VUserDetectorConstruction {
public:
  G4VPhysicalVolume* Construct() override
  {
    auto nist = G4NistManager::Instance();
    auto mat_vacuum = nist->FindOrBuildMaterial("G4_Galactic");
    auto mat_lead = nist->FindOrBuildMaterial("G4_Pb");
    auto world_log = new G4LogicalVolume( new G4Box("World",1*m,1*m,0.4*m),
                                          mat_vacuum, "World" );
    auto world_phys = new G4PVPlacement( nullptr, G4ThreeVector(), world_log,
                                         "World", nullptr, false, 0 );
    auto target_log = new G4LogicalVolume( new G4Box("Target",1*m,1*m,0.1*m),
                                           mat_lead, "Target" );
    new G4PVPlacement( nullptr, G4ThreeVector(0.0,0.0,0.1*m), target_log,
                       "Target", world_log, false, 0 );
    auto detector_log = new G4LogicalVolume( new G4Box("Detector",1*m,1*m,0.1*m),
                                             mat_lead, "Detector" );
    new G4PVPlacement( nullptr, G4ThreeVector(0.0,0.0,0.3*m), detector_log,
                       "Detector", world_log, false, 0 );
    return world_phys;
  }

  //Sensitive detectors are created here (once for each thread in
  //multi-threaded runs):
  void ConstructSDandField() override
  {
    //Setup our MCPL writer:
    auto mcplwriter = new G4MCPLWriter("myoutput.mcpl");
    mcplwriter->AddComment( "Transmission spectrum from 10GeV proton beam on 20cm lead" );
    // mcplwriter->AddComment( ... );          //optionally add comment to header
    // mcplwriter->AddData( ... );             //optionally add binary data blob(s) to header
    // mcplwriter->EnableDoublePrecision();    //optionally enable double precision storage
    // mcplwriter->EnablePolarisation();       //optionally enable storage of polarisation vectors
    // mcplwriter->EnableUniversalWeight(1.0); //optionally enable universal weight

    //Register it with the G4SDManager (which also deletes it at the end, which
    //finishes the output file), and attach it to the logical volume named
    //"Detector":
    G4SDManager::GetSDMpointer()->AddNewDetector( mcplwriter );
    SetSensitiveDetector( "Detector", mcplwriter );
  }
};

class MyGun : public G4VUserPrimaryGeneratorAction {
public:
  MyGun()
  {
    m_gun.SetParticleDefinition(G4ParticleTable::GetParticleTable()->FindParticle("proton"));
    m_gun.SetParticleEnergy(10*GeV);
    m_gun.SetParticlePosition(G4ThreeVector(0.0, 0.0, -1.0*cm));
    m_gun.SetParticleMomentumDirection(G4ThreeVector(0.0, 0.0, 1.0));
  }
  void GeneratePrimaries(G4Event* evt) override
  {
    m_gun.GeneratePrimaryVertex(evt);
  }
private:
  G4ParticleGun m_gun{1};
};

//The user actions, created for each thread in multi-threaded runs:
class MyActions : public G4VUserActionInitialization {
public:
  void Build() const override
  {
    SetUserAction(new MyGun);
  }
};

int main( int, char** ) {
  G4Random::setTheSeed(123456);
  std::unique_ptr<G4RunManager> rm( G4RunManagerFactory::CreateRunManager() );
  rm->SetUserInitialization(new MyGeo);
  rm->SetUserInitialization(G4PhysListFactory().GetReferencePhysList("QGSP_BERT"));
  rm->SetUserInitialization(new MyActions);
  rm->Initialize();
  rm->BeamOn(10);
  //The output file is finished when the run manager is deleted (here by the
  //unique_ptr).
  return 0;
}
