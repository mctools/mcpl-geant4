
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

#ifndef MCPLGeant4_MCPLG4InputMgr_hh
#define MCPLGeant4_MCPLG4InputMgr_hh

#include "G4VUserPrimaryGeneratorAction.hh"
#include "G4ThreeVector.hh"
#include "G4String.hh"
#include "mcplcpp.h"
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <string_view>

class G4ParticleDefinition;

class MCPLG4InputMgr {
public:
  //inputFile is the MCPL file from which the particles are taken:
  explicit MCPLG4InputMgr( const G4String& inputFile );

  //The setters SetParticleRange(), SetFilter(), SetModifier(), and
  //SetPDGCodeZero() must all be called before CreateGenerator() and
  //NumberOfEvents(); calling a setter afterwards will trigger an
  //error.

  //A particle of the input file, as given to the filter and the
  //modifier (in Geant4 units):
  struct Particle {
    const G4ParticleDefinition * definition = nullptr;
    G4ThreeVector position;
    G4ThreeVector direction;
    G4ThreeVector polarisation;
    G4double ekin = 0.0;
    G4double time = 0.0;
    G4double weight = 0.0;
    std::uint32_t userflags = 0;   //0 if the input file has no userflags

    //The value(s) of one field of the per-particle userdata of the
    //particle, for a field obtained with UserdataField():
    template<class T, std::size_t N>
    typename mcpl::UserdataField<T,N>::value_type
    Userdata( const mcpl::UserdataField<T,N>& field ) const;
  private:
    friend class MCPLG4InputMgr;
    const std::uint8_t * m_userdata = nullptr;
    std::uint32_t m_userdata_size = 0;
  };

  //A field of the per-particle userdata in the input file, for use
  //with Particle::Userdata(). Throws if the input file has no
  //per-particle userdata, or no field with this name and exactly this
  //type:
  template<class T, std::size_t N = 0>
  mcpl::UserdataField<T,N> UserdataField( std::string_view name ) const;

  //Use only the particles at positions skip to skip+limit-1 in the
  //input file (positions count all particles of the file, including
  //those ignored for any of the reasons listed at SetFilter()):
  void SetParticleRange( std::uint64_t skip,
                         std::uint64_t limit = UINT64_MAX );

  //Add a filter, a function deciding for each particle of the input
  //file whether it is used (true) or ignored (false). Particles with
  //an invalid weight, with a PDG code unknown to Geant4, or with PDG
  //code 0 when SetPDGCodeZero() is Ignore, are ignored without being
  //passed to the filter. The filter is called in file order and never
  //concurrently, once in the counting pass of NumberOfEvents() and
  //once in the run, so it must give the same answer each time it is
  //called with the same particle data:
  using Filter = std::function<bool( const Particle& )>;
  void SetFilter( Filter );

  //Add a modifier, a function changing each used particle before
  //Geant4 uses it. It may change position, direction, polarisation,
  //ekin, time, and weight; changes to definition and userflags are
  //ignored. It is called in the thread of the event which uses the
  //particle, so it must be thread-safe:
  using Modifier = std::function<void( Particle& )>;
  void SetModifier( Modifier );

  //Determine what to do with particles of PDG code 0. The default is
  //Ignore, but alternatively they can be interpreted as a geantino
  //(neutral or charged):
  enum class PDGCodeZero { Ignore, Geantino, ChargedGeantino };
  void SetPDGCodeZero( PDGCodeZero );

  //Each call to CreateGenerator() creates a new generator and returns
  //a pointer to it, without MCPLG4InputMgr keeping ownership. The
  //returned pointer must be passed to SetUserAction() in Build() of a
  //G4VUserActionInitialization, which makes Geant4 own and delete the
  //generator (otherwise the caller must delete it). All generators
  //created by one MCPLG4InputMgr share its settings and its reading
  //of the input file: event k of the job uses the k-th particle of the
  //input file which is not ignored (counting from the first event of
  //the first run), also with several threads and several runs.
  G4VUserPrimaryGeneratorAction * CreateGenerator() const;

  //The exact number of particles in the particle range of the input
  //file which are not ignored (see SetFilter()) and not yet used by
  //earlier runs, for use as the number of events in BeamOn. Must be
  //called after rm->Initialize(), since the PDG codes are looked up in
  //Geant4's particle table. A number larger than 2147483647 (the
  //largest number of events of one BeamOn) will trigger an error:
  G4int NumberOfEvents() const;

private:
  class Impl;
  class Generator;
  std::shared_ptr<Impl> m_impl;
  const mcpl::MCPLFile& HeaderFile() const;
  [[noreturn]] static void UserdataError();
  static void SetUserdata( Particle&, const std::uint8_t *, std::uint32_t );
};

template<class T, std::size_t N>
inline typename mcpl::UserdataField<T,N>::value_type
MCPLG4InputMgr::Particle::Userdata( const mcpl::UserdataField<T,N>& field ) const
{
  using Field = mcpl::UserdataField<T,N>;
  if ( !m_userdata || static_cast<std::uint64_t>( field.offset() ) + Field::nbytes > m_userdata_size )
    MCPLG4InputMgr::UserdataError();
  typename Field::value_type v;
  std::memcpy( &v, m_userdata + field.offset(), Field::nbytes );
  return v;
}

template<class T, std::size_t N>
inline mcpl::UserdataField<T,N> MCPLG4InputMgr::UserdataField( std::string_view name ) const
{
  return HeaderFile().template userdata_field<T,N>( name );
}

#endif
